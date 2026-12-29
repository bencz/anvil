/* Statements other than arithmetic, control flow and I/O: MOVE,
 * INITIALIZE, DISPLAY, ACCEPT, IF, EVALUATE, SET, SEARCH, INSPECT, STRING
 * and UNSTRING, and the dispatch of every statement. */
#include "codegen.h"

#include <stdlib.h>
#include <string.h>

/* The bytes of an operand known at compile time (its static size, or a constant size value: an INITIALIZE target, whose
 * address may be computed), or -1. */
static int known_size(const operand *op)
{
    if (op->static_size >= 0)
        return op->static_size;
    return op->size && anvil_value_is_const_int(op->size) ? (int)anvil_const_int_signed_value(op->size) : -1;
}

/* A MOVE whose bytes cob_move would copy, with sizes known: the sender's bytes, cut or padded with spaces on the
 * right, as ANVIL's block operations (a move: the items may share storage through REDEFINES).  A group receiver takes
 * any sender's bytes but a figurative constant's or a pointer's; another takes a group, alphanumeric or alphabetic
 * sender's unless it is JUSTIFIED.  A figurative constant of one character fills a group, alphanumeric or alphabetic
 * receiver with it (cob_move's fill_pattern). */
static bool move_bytes(operand *source, operand *target)
{
    int from = source->attr.type, to = target->attr.type;
    int from_size = known_size(source), to_size = known_size(target);
    if (from == COB_TYPE_ALL && cg_byte_type(to) && source->lit && to_size >= 0 && target->data) {
        cob_attr attr;
        unsigned char *pattern;
        int32_t length;
        literal_attr(source->lit, &attr, &pattern, &length);
        unsigned char byte = length > 0 ? pattern[0] : ' ';
        literal_data_release(source->lit, pattern);
        if (length > 1)
            return false;
        if (to_size > 0)
            anvil_build_mem_fill(cg.ctx, target->data, anvil_const_u8(cg.ctx, byte), cg_i32(to_size), NULL);
        return true;
    }
    bool bytes = to == COB_TYPE_GROUP ? from != COB_TYPE_ALL && from != COB_TYPE_POINTER
                                      : cg_byte_type(from) && cg_byte_type(to) && !(target->attr.flags & COB_FLAG_JUSTIFIED);
    if (!bytes || from_size < 0 || to_size < 0 || !source->data || !target->data)
        return false;
    int count = from_size < to_size ? from_size : to_size;
    if (count > 0)
        anvil_build_mem_move(cg.ctx, target->data, source->data, cg_i32(count), NULL);
    if (to_size > count)
        anvil_build_mem_fill(cg.ctx, cg_offset_const(target->data, count), anvil_const_u8(cg.ctx, ' '), cg_i32(to_size - count), NULL);
    return true;
}

void cg_move(operand *source, operand *target)
{
    if (move_bytes(source, target))
        return;
    anvil_value_t *args[] = { cg_field(source), cg_field(target) };
    rt_call(RT_MOVE, args, 2);
}

/* The statements of a conditional phrase: `on` when `taken`, `not_on`
 * when `not_taken` (by default, when `taken` is false). */
void cg_phrase(stmt *s, anvil_value_t *taken, anvil_value_t *not_taken)
{
    if (!s->has_on && !s->has_not_on)
        return;
    anvil_block_t *on = cg_block("phrase");
    anvil_block_t *otherwise = cg_block("phrase_not");
    anvil_block_t *done = cg_block("phrase_end");
    /* An exception phrase (ON SIZE ERROR, AT END, INVALID KEY, ON OVERFLOW, ON EXCEPTION) runs for the rare outcome. */
    anvil_block_t *test = anvil_get_insert_block(cg.ctx);
    cg_cond_branch(taken, on, otherwise);
    if (anvil_block_set_branch_hint(test, 0, ANVIL_BRANCH_UNLIKELY) != ANVIL_OK)
        fatal_error("internal error: cannot mark an exception phrase unlikely: %s", anvil_ctx_get_error(cg.ctx));
    cg_set_block(on);
    cg_statements(&s->on);
    anvil_build_br(cg.ctx, done);
    cg_set_block(otherwise);
    if (not_taken) {
        anvil_block_t *not_on = cg_block("phrase_not_on");
        cg_cond_branch(not_taken, not_on, done);
        cg_set_block(not_on);
    }
    cg_statements(&s->not_on);
    anvil_build_br(cg.ctx, done);
    cg_set_block(done);
}

static void move_statement(stmt *s)
{
    if (s->u.move.corresponding) {
        const ref *source = s->u.move.source;
        for (size_t i = 0; i < s->u.move.targets.count; i++) {
            ref *target = VEC_AT(s->u.move.targets, i);
            if (source->kind != REF_ITEM || !source->item || source->item->category != CAT_GROUP || !target->item ||
                target->item->category != CAT_GROUP) {
                error_at(s->loc, "MOVE CORRESPONDING takes group items");
                continue;
            }
            vec sources = { 0 }, targets = { 0 };
            corresponding_pairs(source->item, target->item, false, &sources, &targets);
            operand source_group = cg_operand(source);
            operand target_group = cg_operand(target);
            for (size_t k = 0; k < sources.count; k++) {
                operand from = cg_sub_operand(&source_group, VEC_AT(sources, k));
                operand to = cg_sub_operand(&target_group, VEC_AT(targets, k));
                cg_move(&from, &to);
            }
            free(sources.items);
            free(targets.items);
        }
        return;
    }
    operand source = cg_operand(s->u.move.source);
    for (size_t i = 0; i < s->u.move.targets.count; i++) {
        ref *target_ref = VEC_AT(s->u.move.targets, i);
        if (target_ref->item && target_ref->item->is_index_name) {
            error_at(target_ref->loc, "an index name is set with SET, not MOVE");
            continue;
        }
        const ref *from = s->u.move.source;
        const data_item *item = target_ref->item;
        figurative fig = from->kind == REF_LITERAL && from->lit.kind == LIT_FIGURATIVE ? from->lit.figurative : FIG_NONE;
        bool characters = fig == FIG_SPACE || fig == FIG_QUOTE || fig == FIG_HIGH_VALUE || fig == FIG_LOW_VALUE;
        if (characters && item && item->category == CAT_NUMERIC && item->usage != USAGE_DISPLAY) {
            /* SPACE, QUOTE, HIGH-VALUE and LOW-VALUE are characters (ISO 1989): a binary, packed or floating item
             * has no place for them. */
            static const char *const usages[] = { [USAGE_BINARY] = "BINARY", [USAGE_COMP5] = "COMP-5", [USAGE_PACKED] = "PACKED-DECIMAL",
                                                  [USAGE_FLOAT] = "COMP-1", [USAGE_DOUBLE] = "COMP-2" };
            const char *usage = item->usage < sizeof usages / sizeof usages[0] && usages[item->usage] ? usages[item->usage] : "of its usage";
            error_at(target_ref->loc, "a figurative constant other than ZERO cannot be moved to the numeric item '%s' of usage %s",
                     item->name ? item->name : "FILLER", usage);
            continue;
        }
        operand target = cg_receiving_operand(target_ref);
        cg_move(&source, &target);
    }
}

static bool initialized(const data_item *item, bool filler)
{
    return item->level != 88 && item->level != 66 && !item->redefines && (filler || !item->is_filler) && item->category != CAT_INDEX &&
           !item->is_index_name;
}

static const initialize_replacing *replacing_for(stmt *s, category c)
{
    for (size_t i = 0; i < s->u.initialize.replacing.count; i++) {
        initialize_replacing *r = VEC_AT(s->u.initialize.replacing, i);
        if (r->category == c)
            return r;
    }
    return NULL;
}

/* Initializes `item` (subordinate of the target `top`), whose storage is
 * at `address`. */
static void initialize_item(stmt *s, data_item *item, anvil_value_t *address, bool top)
{
    if (!top && !initialized(item, s->u.initialize.filler))
        return;
    if (item->category == CAT_GROUP) {
        int occurrences = !top && item->occurs_max ? item->occurs_max : 1;
        for (data_item *c = item->first_child; c; c = c->next_sibling)
            if (c->level != 88 && c->level != 66)
                initialize_item(s, c, cg_offset_const(address, c->offset - item->offset), false);
        if (occurrences > 1) {
            anvil_value_t *args[] = { address, cg_i32(item->size), cg_i32(occurrences - 1) };
            rt_call(RT_REPLICATE, args, 3);
        }
        return;
    }
    if (item->category == CAT_POINTER)
        return;
    operand target = { 0 };
    target.item = item;
    item_attr(item, &target.attr);
    target.data = address;
    target.size = cg_i32(item->size);
    target.static_size = -1;
    operand source;
    if (s->u.initialize.replacing.count) {
        const initialize_replacing *r = replacing_for(s, item->category);
        if (!r)
            return;
        source = cg_operand(r->value);
    } else {
        literal *fill = xcalloc(1, sizeof *fill);
        *fill = initial_fill(item);
        source = cg_literal_operand(fill);
    }
    cg_move(&source, &target);
    int occurrences = !top && item->occurs_max ? item->occurs_max : 1;
    if (occurrences > 1) {
        anvil_value_t *args[] = { address, cg_i32(item->size), cg_i32(occurrences - 1) };
        rt_call(RT_REPLICATE, args, 3);
    }
}

static void initialize_statement(stmt *s)
{
    for (size_t i = 0; i < s->u.initialize.targets.count; i++) {
        ref *r = VEC_AT(s->u.initialize.targets, i);
        if (!r->item)
            continue;
        operand target = cg_operand(r);
        if (r->refmod_start) {
            operand space = cg_literal_operand(&(literal){ LIT_FIGURATIVE, false, FIG_SPACE, " ", 1, false, 0, 0, " ", r->loc });
            cg_move(&space, &target);
            continue;
        }
        initialize_item(s, r->item, target.data, true);
    }
}

static anvil_value_t *display_device(stmt *s)
{
    switch (s->u.display.target) {
    case DISPLAY_FILE:
        return file_handle(s->u.display.file);
    case DISPLAY_ERROR: {
        anvil_value_t *args[] = { cg_i32(1) };
        return rt_call(RT_CONSOLE, args, 1);
    }
    default: {
        anvil_value_t *args[] = { cg_i32(0) };
        return rt_call(RT_CONSOLE, args, 1);
    }
    }
}

static void display_statement(stmt *s)
{
    if (s->u.display.screens.count) {
        screen_display_statement(s);
        return;
    }
    anvil_value_t *target = display_device(s);
    for (size_t i = 0; i < s->u.display.operands.count; i++) {
        ref *r = VEC_AT(s->u.display.operands, i);
        anvil_value_t *field;
        if (r->kind == REF_LITERAL && r->lit.kind == LIT_NUMERIC) {
            /* A numeric literal prints as written. */
            literal *text = xcalloc(1, sizeof *text);
            text->kind = LIT_ALPHANUMERIC;
            text->bytes = r->lit.text;
            text->length = strlen(r->lit.text);
            text->loc = r->loc;
            operand op = cg_literal_operand(text);
            field = cg_field(&op);
        } else
            field = cg_ref_field(r);
        anvil_value_t *args[] = { target, field };
        rt_call(RT_DISPLAY, args, 2);
    }
    anvil_value_t *args[] = { target, cg_i32(s->u.display.no_advancing ? 0 : 1) };
    rt_call(RT_DISPLAY_END, args, 2);
}

static void accept_statement(stmt *s)
{
    if (s->u.accept.screen || s->u.accept.source == ACCEPT_LINES || s->u.accept.source == ACCEPT_COLUMNS ||
        s->u.accept.source == ACCEPT_ESCAPE_KEY) {
        screen_accept_statement(s);
        return;
    }
    if (!s->u.accept.target)
        return;
    anvil_value_t *field = cg_ref_field(s->u.accept.target);
    if (s->u.accept.source == ACCEPT_CONSOLE) {
        /* ON EXCEPTION: the input has ended (the item is unchanged). */
        anvil_value_t *args[] = { field };
        anvil_value_t *ended = rt_call(RT_ACCEPT, args, 1);
        cg_phrase(s, anvil_build_cmp_ne(cg.ctx, ended, cg_i32(0), "input_ended"), NULL);
        return;
    }
    static const int sources[] = {
        [ACCEPT_DATE] = COB_ACCEPT_DATE,         [ACCEPT_DATE_YYYYMMDD] = COB_ACCEPT_DATE_YYYYMMDD, [ACCEPT_DAY] = COB_ACCEPT_DAY,
        [ACCEPT_DAY_YYYYDDD] = COB_ACCEPT_DAY_YYYYDDD, [ACCEPT_DAY_OF_WEEK] = COB_ACCEPT_DAY_OF_WEEK, [ACCEPT_TIME] = COB_ACCEPT_TIME,
    };
    anvil_value_t *args[] = { field, cg_i32(sources[s->u.accept.source]) };
    rt_call(RT_ACCEPT_FROM, args, 2);
    /* The date and time are always there: NOT ON EXCEPTION. */
    cg_phrase(s, anvil_const_i1(cg.ctx, false), NULL);
}

static void if_statement(stmt *s)
{
    anvil_value_t *condition = cg_condition(s->u.if_.condition);
    anvil_block_t *then = cg_block("then");
    anvil_block_t *otherwise = cg_block("else");
    anvil_block_t *done = cg_block("end_if");
    cg_cond_branch(condition, then, otherwise);
    cg_set_block(then);
    cg_statements(&s->u.if_.then_part);
    anvil_build_br(cg.ctx, done);
    cg_set_block(otherwise);
    cg_statements(&s->u.if_.else_part);
    anvil_build_br(cg.ctx, done);
    cg_set_block(done);
}

/* An EVALUATE subject evaluated once: a numeric expression or function as a decimal of its own (`decimal`), an
 * alphanumeric function result as its field (the ring of results keeps it through the statement); NULL for a
 * subject read in place (an item or a literal, which no object changes). */
typedef struct subject_value {
    anvil_value_t *decimal;
    anvil_value_t *field;
} subject_value;

static subject_value evaluate_once(const evaluate_subject *subject)
{
    subject_value v = { NULL, NULL };
    const expr *e = subject->value;
    if (subject->kind != EVAL_VALUE || (e->kind == EXPR_OPERAND && e->operand->kind != REF_FUNCTION))
        return v;
    if (!cg_is_alphanumeric_operand(e)) {
        v.decimal = cg_alloca(cg.decimal_type, "subject");
        anvil_value_t *zero[] = { v.decimal, cg_i64(0), cg_i32(0) };
        rt_call(RT_DECIMAL_SET_INT, zero, 3);
        anvil_value_t *add[] = { v.decimal, cg_decimal_of(e) };
        rt_call(RT_DECIMAL_ADD, add, 2);
        return v;
    }
    /* An alphanumeric result copied, padded with spaces (as comparisons pad), into storage of the statement's own:
     * a WHEN body's statements reuse the field slots, and other functions the ring of results. */
    operand result = cg_operand(e->operand);
    int bound = cg_function_result_bound(e->operand);
    if (bound <= 0) {
        error_at(e->loc, "an EVALUATE subject function whose result's size is not known at compile time is not supported");
        return v;
    }
    operand copy = { 0 };
    copy.attr.type = COB_TYPE_ALPHANUMERIC;
    copy.attr.currency = '$';
    copy.data = cg_alloca_bytes(bound, "subject");
    copy.size = cg_i32(bound);
    copy.static_size = bound;
    cg_move(&result, &copy);
    v.field = cg_alloca(cg.field_type, "subject_field");
    cg_store(cg_byte_pointer(copy.data), anvil_build_struct_gep(cg.ctx, cg.field_type, v.field, 0, "data"));
    cg_store(cg_byte_pointer(cg_attr(&copy.attr)), anvil_build_struct_gep(cg.ctx, cg.field_type, v.field, 1, "attr"));
    cg_store(copy.size, anvil_build_struct_gep(cg.ctx, cg.field_type, v.field, 2, "size"));
    return v;
}

/* The subject compared with an object, the subject's value taken once. */
static anvil_value_t *compare_subject(const evaluate_subject *subject, const subject_value *saved, relation rel, const expr *object)
{
    if (saved->decimal && !cg_is_alphanumeric_operand(object)) {
        anvil_value_t *args[] = { saved->decimal, cg_decimal_of(object) };
        return cg_relation_of(rt_call(RT_DECIMAL_COMPARE, args, 2), rel);
    }
    if (saved->decimal || saved->field) {
        if (object->kind != EXPR_OPERAND) {
            error_at(object->loc, "an arithmetic expression is compared with a nonnumeric operand");
            return anvil_const_i1(cg.ctx, false);
        }
        anvil_value_t *field = saved->field ? saved->field : cg_decimal_field(saved->decimal);
        anvil_value_t *args[] = { field, cg_ref_field(object->operand) };
        return cg_relation_of(rt_call(RT_COMPARE, args, 2), rel);
    }
    return cg_compare(subject->value, rel, object);
}

static anvil_value_t *match_object(evaluate_subject *subject, const subject_value *saved, anvil_value_t *subject_truth, evaluate_object *object)
{
    switch (object->kind) {
    case EVAL_ANY:
        return anvil_const_i1(cg.ctx, true);
    case EVAL_TRUE:
    case EVAL_FALSE: {
        if (subject->kind == EVAL_VALUE) {
            error_at(object->value ? object->value->loc : subject->value->loc, "TRUE and FALSE match a condition subject");
            return anvil_const_i1(cg.ctx, false);
        }
        bool want = object->kind == EVAL_TRUE;
        return want ? subject_truth : anvil_build_xor(cg.ctx, subject_truth, anvil_const_i1(cg.ctx, true), "false");
    }
    case EVAL_CONDITION: {
        anvil_value_t *truth = cg_condition(object->condition);
        anvil_value_t *differ = anvil_build_xor(cg.ctx, truth, subject_truth, "differ");
        return anvil_build_xor(cg.ctx, differ, anvil_const_i1(cg.ctx, true), "same");
    }
    case EVAL_VALUE: {
        if (subject->kind != EVAL_VALUE) {
            error_at(object->value->loc, "a condition subject is matched by conditions, TRUE, FALSE or ANY");
            return anvil_const_i1(cg.ctx, false);
        }
        anvil_value_t *match;
        if (object->thru) {
            anvil_value_t *low = compare_subject(subject, saved, REL_GREATER_EQUAL, object->value);
            anvil_value_t *high = compare_subject(subject, saved, REL_LESS_EQUAL, object->thru);
            match = anvil_build_and(cg.ctx, low, high, "in_range");
        } else
            match = compare_subject(subject, saved, REL_EQUAL, object->value);
        if (object->negated)
            match = anvil_build_xor(cg.ctx, match, anvil_const_i1(cg.ctx, true), "not");
        return match;
    }
    }
    return anvil_const_i1(cg.ctx, false);
}

static void evaluate_statement(stmt *s)
{
    size_t count = s->u.evaluate.subjects.count;
    anvil_value_t **truth = xcalloc(count, sizeof *truth);
    subject_value *saved = xcalloc(count, sizeof *saved);
    for (size_t i = 0; i < count; i++) {
        evaluate_subject *subject = VEC_AT(s->u.evaluate.subjects, i);
        saved[i] = evaluate_once(subject);
        if (subject->kind == EVAL_CONDITION)
            truth[i] = cg_condition(subject->condition);
        else if (subject->kind == EVAL_TRUE || subject->kind == EVAL_FALSE)
            truth[i] = anvil_const_i1(cg.ctx, subject->kind == EVAL_TRUE);
    }
    anvil_block_t *done = cg_block("end_evaluate");
    for (size_t w = 0; w < s->u.evaluate.whens.count; w++) {
        evaluate_when *when = VEC_AT(s->u.evaluate.whens, w);
        anvil_block_t *body = cg_block("when");
        anvil_block_t *next = cg_block("when_next");
        for (size_t a = 0; a < when->alternatives.count; a++) {
            vec *objects = VEC_AT(when->alternatives, a);
            anvil_block_t *alternative_next = a + 1 < when->alternatives.count ? cg_block("when_or") : next;
            for (size_t i = 0; i < objects->count && i < count; i++) {
                anvil_value_t *match = match_object(VEC_AT(s->u.evaluate.subjects, i), &saved[i], truth[i], VEC_AT(*objects, i));
                anvil_block_t *more = i + 1 < objects->count ? cg_block("when_also") : body;
                cg_cond_branch(match, more, alternative_next);
                cg_set_block(more);
            }
            if (alternative_next != next)
                cg_set_block(alternative_next);
        }
        cg_set_block(body);
        cg_statements(&when->statements);
        anvil_build_br(cg.ctx, done);
        cg_set_block(next);
    }
    cg_statements(&s->u.evaluate.other);
    anvil_build_br(cg.ctx, done);
    cg_set_block(done);
    free(truth);
    free(saved);
}

static void set_statement(stmt *s)
{
    for (size_t i = 0; i < s->u.set.targets.count; i++) {
        ref *r = VEC_AT(s->u.set.targets, i);
        if (!r->item)
            continue;
        switch (s->u.set.kind) {
        case SET_TRUE:
        case SET_FALSE:
            cg_set_condition(r, s->u.set.kind == SET_TRUE);
            break;
        case SET_TO: {
            operand target = cg_operand(r);
            if (r->item->category != CAT_NUMERIC && r->item->category != CAT_INDEX) {
                error_at(r->loc, "SET ... TO needs an index or numeric item");
                break;
            }
            cg_store_integer(&target, cg_integer(s->u.set.value));
            break;
        }
        case SET_UP:
        case SET_DOWN: {
            operand target = cg_operand(r);
            anvil_value_t *delta = cg_integer(s->u.set.value);
            if (s->u.set.kind == SET_DOWN)
                delta = anvil_build_neg(cg.ctx, delta, "down");
            expr current = { EXPR_OPERAND, r->loc, NULL, NULL, r };
            anvil_value_t *now = cg_integer(&current);
            cg_store_integer(&target, anvil_build_add(cg.ctx, now, delta, "index"));
            break;
        }
        }
    }
}

/* The occurrence count of a table now: its DEPENDING ON item, or its
 * maximum. */
static anvil_value_t *occurrences(data_item *table)
{
    if (!table->depending)
        return cg_i64(table->occurs_max);
    ref r = { REF_ITEM, table->loc, table->depending, { 0 }, NULL, NULL, { 0 }, 0, { 0 } };
    expr e = { EXPR_OPERAND, table->loc, NULL, NULL, &r };
    return cg_integer(&e);
}

static data_item *search_index(stmt *s, data_item *table)
{
    ref *varying = s->u.search.varying;
    if (varying && varying->item && varying->item->is_index_name)
        for (size_t i = 0; i < table->index_names.count; i++)
            if (VEC_AT(table->index_names, i) == varying->item)
                return varying->item;
    if (!table->index_names.count) {
        error_at(s->loc, "SEARCH: the table '%s' has no INDEXED BY", table->name ? table->name : "FILLER");
        return NULL;
    }
    return VEC_AT(table->index_names, 0);
}

static void serial_search(stmt *s, data_item *table, data_item *index)
{
    anvil_block_t *loop = cg_block("search");
    anvil_block_t *at_end = cg_block("search_end");
    anvil_block_t *test = cg_block("search_when");
    anvil_block_t *done = cg_block("search_done");
    anvil_build_br(cg.ctx, loop);
    cg_set_block(loop);
    cg_statement_start();
    anvil_value_t *position = cg_index_value(index);
    anvil_value_t *past = anvil_build_cmp_gt(cg.ctx, position, occurrences(table), "past");
    anvil_value_t *below = anvil_build_cmp_lt(cg.ctx, position, cg_i64(1), "below");
    cg_cond_branch(anvil_build_or(cg.ctx, past, below, "outside"), at_end, test);
    cg_set_block(at_end);
    cg_statements(&s->on);
    anvil_build_br(cg.ctx, done);
    cg_set_block(test);
    for (size_t i = 0; i < s->u.search.whens.count; i++) {
        search_when *w = VEC_AT(s->u.search.whens, i);
        cg_statement_start();
        anvil_value_t *condition = cg_condition(w->condition);
        anvil_block_t *found = cg_block("search_found");
        anvil_block_t *next = cg_block("search_next");
        cg_cond_branch(condition, found, next);
        cg_set_block(found);
        cg_statements(&w->statements);
        anvil_build_br(cg.ctx, done);
        cg_set_block(next);
    }
    cg_statement_start();
    cg_index_store(index, anvil_build_add(cg.ctx, cg_index_value(index), cg_i64(1), "next"));
    ref *varying = s->u.search.varying;
    if (varying && varying->item && varying->item != index) {
        expr current = { EXPR_OPERAND, varying->loc, NULL, NULL, varying };
        operand target = cg_operand(varying);
        cg_store_integer(&target, anvil_build_add(cg.ctx, cg_integer(&current), cg_i64(1), "varying"));
    }
    anvil_build_br(cg.ctx, loop);
    cg_set_block(done);
}

typedef struct key_test {
    occurs_key *key;
    const expr *key_side;
    const expr *argument;
    const cond *condition_name;
} key_test;

static occurs_key *key_of(data_item *table, const expr *e)
{
    if (e->kind != EXPR_OPERAND || e->operand->kind != REF_ITEM || !e->operand->item)
        return NULL;
    for (size_t i = 0; i < table->keys.count; i++) {
        occurs_key *key = VEC_AT(table->keys, i);
        if (key->item == e->operand->item)
            return key;
    }
    return NULL;
}

static bool collect_key_tests(data_item *table, const cond *c, vec *tests)
{
    if (c->kind == COND_AND)
        return collect_key_tests(table, c->left, tests) && collect_key_tests(table, c->right, tests);
    key_test *t = xcalloc(1, sizeof *t);
    if (c->kind == COND_RELATION && c->relation == REL_EQUAL) {
        if ((t->key = key_of(table, c->subject))) {
            t->key_side = c->subject;
            t->argument = c->object;
        } else if ((t->key = key_of(table, c->object))) {
            t->key_side = c->object;
            t->argument = c->subject;
        }
    } else if (c->kind == COND_NAME && c->name->item && c->name->item->parent) {
        ref *variable = xcalloc(1, sizeof *variable);
        *variable = *c->name;
        variable->item = c->name->item->parent;
        expr *e = expr_of_ref(variable);
        if ((t->key = key_of(table, e)) && c->name->item->condition_values.count == 1 &&
            !((value_range *)VEC_AT(c->name->item->condition_values, 0))->has_thru) {
            t->key_side = e;
            ref *value = xcalloc(1, sizeof *value);
            value->kind = REF_LITERAL;
            value->loc = c->loc;
            value->lit = ((value_range *)VEC_AT(c->name->item->condition_values, 0))->from;
            t->argument = expr_of_ref(value);
        } else
            t->key = NULL;
    }
    if (!t->key) {
        error_at(c->loc, "SEARCH ALL: WHEN tests KEY items of the table for equality, joined by AND");
        return false;
    }
    vec_push(tests, t);
    return true;
}

static void binary_search(stmt *s, data_item *table, data_item *index)
{
    if (!table->keys.count) {
        error_at(s->loc, "SEARCH ALL: the table '%s' has no KEY", table->name ? table->name : "FILLER");
        return;
    }
    if (s->u.search.whens.count != 1) {
        error_at(s->loc, "SEARCH ALL has one WHEN");
        return;
    }
    search_when *w = VEC_AT(s->u.search.whens, 0);
    vec tests = { 0 };
    if (!collect_key_tests(table, w->condition, &tests))
        return;
    /* The keys in the order the table declares them decide the direction. */
    vec ordered = { 0 };
    for (size_t k = 0; k < table->keys.count; k++)
        for (size_t i = 0; i < tests.count; i++)
            if (((key_test *)VEC_AT(tests, i))->key == VEC_AT(table->keys, k))
                vec_push(&ordered, VEC_AT(tests, i));
    /* ISO 1989: a KEY tested needs every KEY declared before it tested too. */
    for (size_t k = 0; k < ordered.count; k++) {
        occurs_key *key = ((key_test *)VEC_AT(ordered, k))->key;
        if (key != VEC_AT(table->keys, k)) {
            occurs_key *missing = VEC_AT(table->keys, k);
            error_at(w->condition->loc, "SEARCH ALL: WHEN tests a KEY without '%s', a KEY declared before it",
                     missing->item && missing->item->name ? missing->item->name : "?");
            break;
        }
    }
    anvil_value_t *low = cg_alloca(cg.i64, "low");
    anvil_value_t *high = cg_alloca(cg.i64, "high");
    cg_store(cg_i64(1), low);
    cg_store(occurrences(table), high);
    anvil_block_t *loop = cg_block("search_all");
    anvil_block_t *probe = cg_block("search_probe");
    anvil_block_t *at_end = cg_block("search_all_end");
    anvil_block_t *found = cg_block("search_all_found");
    anvil_block_t *done = cg_block("search_all_done");
    anvil_build_br(cg.ctx, loop);
    cg_set_block(loop);
    cg_statement_start();
    anvil_value_t *l = cg_load(cg.i64, low, "low");
    anvil_value_t *h = cg_load(cg.i64, high, "high");
    cg_cond_branch(anvil_build_cmp_gt(cg.ctx, l, h, "empty"), at_end, probe);
    cg_set_block(probe);
    anvil_value_t *mid = anvil_build_sdiv(cg.ctx, anvil_build_add(cg.ctx, l, h, "sum"), cg_i64(2), "mid");
    cg_index_store(index, mid);
    for (size_t i = 0; i < ordered.count; i++) {
        key_test *t = VEC_AT(ordered, i);
        anvil_value_t *order = cg_order(t->key_side, t->argument);
        anvil_block_t *smaller = cg_block("key_smaller");
        anvil_block_t *larger = cg_block("key_larger");
        anvil_block_t *equal = cg_block("key_equal");
        anvil_block_t *not_equal = cg_block("key_differs");
        cg_cond_branch(anvil_build_cmp_eq(cg.ctx, order, cg_i32(0), "same"), equal, not_equal);
        cg_set_block(not_equal);
        anvil_value_t *below = anvil_build_cmp_lt(cg.ctx, order, cg_i32(0), "below");
        /* Ascending: the element is below the argument, look above it. */
        if (t->key->ascending)
            cg_cond_branch(below, smaller, larger);
        else
            cg_cond_branch(below, larger, smaller);
        cg_set_block(smaller);
        cg_store(anvil_build_add(cg.ctx, mid, cg_i64(1), "up"), low);
        anvil_build_br(cg.ctx, loop);
        cg_set_block(larger);
        cg_store(anvil_build_sub(cg.ctx, mid, cg_i64(1), "down"), high);
        anvil_build_br(cg.ctx, loop);
        cg_set_block(equal);
    }
    anvil_build_br(cg.ctx, found);
    cg_set_block(at_end);
    cg_statements(&s->on);
    anvil_build_br(cg.ctx, done);
    cg_set_block(found);
    cg_statements(&w->statements);
    anvil_build_br(cg.ctx, done);
    cg_set_block(done);
    for (size_t i = 0; i < tests.count; i++)
        free(VEC_AT(tests, i));
    free(tests.items);
    free(ordered.items);
}

static void search_statement(stmt *s)
{
    data_item *table = s->u.search.table ? s->u.search.table->item : NULL;
    if (!table || !table->occurs_max) {
        error_at(s->loc, "SEARCH needs a table (an item with OCCURS)");
        return;
    }
    data_item *index = search_index(s, table);
    if (!index)
        return;
    if (s->u.search.all)
        binary_search(s, table, index);
    else
        serial_search(s, table, index);
}

static anvil_value_t *optional_field(const ref *r)
{
    return r ? cg_ref_field(r) : cg_null();
}

static void regions(vec *list)
{
    for (size_t i = 0; i < list->count; i++) {
        inspect_region *r = VEC_AT(*list, i);
        anvil_value_t *args[] = { cg_ref_field(r->delimiter) };
        rt_call(r->after ? RT_INSPECT_AFTER : RT_INSPECT_BEFORE, args, 1);
    }
}

/* The size of an operand known at compile time, -1 when it is not (a
 * figurative constant takes the size of the operand it pairs with). */
static int fixed_size(const ref *r)
{
    if (r->kind == REF_LITERAL)
        return r->lit.figurative != FIG_NONE || r->lit.all ? -1 : (int)r->lit.length;
    if (r->kind == REF_ITEM && r->item && !r->refmod_start && !item_odo(r->item))
        return r->item->size;
    return -1;
}

/* REPLACING and CONVERTING pair operands of one size (CHARACTERS BY one
 * character). */
static void check_inspect_sizes(const stmt *s)
{
    for (size_t i = 0; i < s->u.inspect.replacing.count; i++) {
        inspect_phrase *p = VEC_AT(s->u.inspect.replacing, i);
        int by = fixed_size(p->by);
        int pattern = p->mode == COB_INSPECT_CHARACTERS ? 1 : p->pattern ? fixed_size(p->pattern) : -1;
        if (by >= 0 && pattern >= 0 && by != pattern)
            error_at(p->by->loc, "INSPECT REPLACING: the BY operand is %d characters long, the operand it replaces %d", by, pattern);
    }
    if (s->u.inspect.converting) {
        int from = fixed_size(s->u.inspect.from);
        int to = fixed_size(s->u.inspect.to);
        if (from >= 0 && to >= 0 && from != to)
            error_at(s->u.inspect.to->loc, "INSPECT CONVERTING: the TO operand is %d characters long, the operand it converts %d", to, from);
    }
}

static void inspect_statement(stmt *s)
{
    check_inspect_sizes(s);
    anvil_value_t *init[] = { cg_ref_field(s->u.inspect.target) };
    rt_call(RT_INSPECT_INIT, init, 1);
    for (size_t i = 0; i < s->u.inspect.tallying.count; i++) {
        inspect_phrase *p = VEC_AT(s->u.inspect.tallying, i);
        anvil_value_t *target[] = { cg_ref_field(p->counter) };
        rt_call(RT_INSPECT_TALLY_TARGET, target, 1);
        regions(&p->regions);
        anvil_value_t *args[] = { cg_i32(p->mode), optional_field(p->pattern) };
        rt_call(RT_INSPECT_TALLY, args, 2);
    }
    for (size_t i = 0; i < s->u.inspect.replacing.count; i++) {
        inspect_phrase *p = VEC_AT(s->u.inspect.replacing, i);
        regions(&p->regions);
        anvil_value_t *args[] = { cg_i32(p->mode), optional_field(p->pattern), cg_ref_field(p->by) };
        rt_call(RT_INSPECT_REPLACE, args, 3);
    }
    if (s->u.inspect.converting) {
        regions(&s->u.inspect.converting_regions);
        anvil_value_t *args[] = { cg_ref_field(s->u.inspect.from), cg_ref_field(s->u.inspect.to) };
        rt_call(RT_INSPECT_CONVERTING, args, 2);
    }
    rt_call(RT_INSPECT_FINISH, NULL, 0);
}

static void string_statement(stmt *s)
{
    anvil_value_t *init[] = { cg_ref_field(s->u.string.target), optional_field(s->u.string.pointer) };
    rt_call(RT_STRING_INIT, init, 2);
    for (size_t i = 0; i < s->u.string.sources.count; i++) {
        string_source *src = VEC_AT(s->u.string.sources, i);
        anvil_value_t *delimiter[] = { optional_field(src->delimiter) };
        rt_call(RT_STRING_DELIMITED, delimiter, 1);
        anvil_value_t *source[] = { cg_ref_field(src->source) };
        rt_call(RT_STRING_APPEND, source, 1);
    }
    anvil_value_t *overflow = rt_call(RT_STRING_FINISH, NULL, 0);
    cg_phrase(s, anvil_build_cmp_ne(cg.ctx, overflow, cg_i32(0), "overflow"), NULL);
}

static void unstring_statement(stmt *s)
{
    anvil_value_t *init[] = { cg_ref_field(s->u.unstring.source), optional_field(s->u.unstring.pointer) };
    rt_call(RT_UNSTRING_INIT, init, 2);
    for (size_t i = 0; i < s->u.unstring.delimiters.count; i++) {
        unstring_delimiter *d = VEC_AT(s->u.unstring.delimiters, i);
        anvil_value_t *args[] = { cg_ref_field(d->delimiter), cg_i32(d->all ? 1 : 0) };
        rt_call(RT_UNSTRING_DELIMITER, args, 2);
    }
    for (size_t i = 0; i < s->u.unstring.targets.count; i++) {
        unstring_target *t = VEC_AT(s->u.unstring.targets, i);
        anvil_value_t *args[] = { cg_ref_field(t->target), optional_field(t->delimiter), optional_field(t->count) };
        rt_call(RT_UNSTRING_INTO, args, 3);
    }
    anvil_value_t *args[] = { optional_field(s->u.unstring.tallying) };
    anvil_value_t *overflow = rt_call(RT_UNSTRING_FINISH, args, 1);
    cg_phrase(s, anvil_build_cmp_ne(cg.ctx, overflow, cg_i32(0), "overflow"), NULL);
}

/* A statement's instructions take its line; those its enclosing statement
 * builds after it, the enclosing one's. */
static void statement(stmt *s);

void cg_statement(stmt *s)
{
    anvil_debug_loc_t outer = anvil_get_debug_loc(cg.ctx);
    cg_debug_loc(s->loc);
    statement(s);
    if (cobcy_options.debug_info)
        anvil_set_debug_loc(cg.ctx, outer.file, outer.line, outer.column);
}

static void statement(stmt *s)
{
    cg_statement_start();
    switch (s->kind) {
    case ST_ACCEPT:
        accept_statement(s);
        break;
    case ST_ARITHMETIC:
        cg_arithmetic(s);
        break;
    case ST_CALL:
        cg_call(s);
        break;
    case ST_ALTER:
        cg_alter(s);
        break;
    case ST_CANCEL:
        cg_cancel(s);
        break;
    case ST_CLOSE:
        cg_close(s);
        break;
    case ST_CONTINUE:
        break;
    case ST_DELETE:
        cg_delete(s);
        break;
    case ST_DISPLAY:
        display_statement(s);
        break;
    case ST_EVALUATE:
        evaluate_statement(s);
        break;
    case ST_EXIT:
        cg_exit(s);
        break;
    case ST_GOBACK:
    case ST_STOP_RUN:
        cg_stop(s);
        break;
    case ST_GO_TO:
        cg_go_to(s);
        break;
    case ST_IF:
        if_statement(s);
        break;
    case ST_INITIALIZE:
        initialize_statement(s);
        break;
    case ST_INSPECT:
        inspect_statement(s);
        break;
    case ST_MOVE:
        move_statement(s);
        break;
    case ST_NEXT_SENTENCE:
        cg_branch(cg.sentence_end);
        break;
    case ST_OPEN:
        cg_open(s);
        break;
    case ST_PERFORM:
        cg_perform(s);
        break;
    case ST_READ:
        cg_read(s);
        break;
    case ST_RELEASE:
        cg_release(s);
        break;
    case ST_RETURN:
        cg_return(s);
        break;
    case ST_REWRITE:
    case ST_WRITE:
        cg_write(s);
        break;
    case ST_SEARCH:
        search_statement(s);
        break;
    case ST_SET:
        set_statement(s);
        break;
    case ST_SORT:
        cg_sort(s);
        break;
    case ST_START:
        cg_start(s);
        break;
    case ST_STRING:
        string_statement(s);
        break;
    case ST_UNSTRING:
        unstring_statement(s);
        break;
    }
}

void cg_statements(vec *statements)
{
    for (size_t i = 0; i < statements->count; i++)
        cg_statement(VEC_AT(*statements, i));
}
