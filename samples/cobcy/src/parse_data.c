/* The data division and the file-control entries (SELECT, FD, SD). */
#include "parser.h"
#include "../coblib/cob_internal.h"

#include <stdlib.h>
#include <string.h>

static qualname *new_qualname(void)
{
    qualname *q = xcalloc(1, sizeof *q);
    *q = parse_qualname();
    return q;
}

static file_def *file_named(const char *name)
{
    for (size_t i = 0; i < P.prog->files.count; i++) {
        file_def *f = VEC_AT(P.prog->files, i);
        if (strcmp(f->name, name) == 0)
            return f;
    }
    return NULL;
}

static int parse_integer(const char *what)
{
    token t = next_token();
    if (t.kind != TOK_NUMBER || strchr(t.text, '.') || t.text[0] == '-' || t.text[0] == '+') {
        if (!P.recovering)
            error_at(t.loc, "%s: an unsigned integer expected near '%s'", what, t.text);
        P.recovering = true;
        return 0;
    }
    const char *digits = t.text;
    while (*digits == '0' && digits[1])
        digits++;
    if (strlen(digits) > INT32_DIGITS) {
        error_at(t.loc, "%s: %s has more than %d digits", what, t.text, INT32_DIGITS);
        /* A count that raises no other error. */
        return 1;
    }
    return atoi(digits);
}

void parse_select(void)
{
    next_token();
    bool optional = accept_word("optional");
    char *name = expect_name("a file name");
    if (!name)
        return;
    if (file_named(name)) {
        error_at(P.last.loc, "file '%s' is defined twice", name);
        skip_to_period();
        return;
    }
    file_def *f = xcalloc(1, sizeof *f);
    f->name = name;
    f->loc = P.last.loc;
    f->program = P.prog;
    f->optional = optional;
    f->organization = ORG_SEQUENTIAL;
    f->access = COB_ACCESS_SEQUENTIAL;
    vec_push(&P.prog->files, f);
    symtab_add_file(P.prog, f);
    while (!at_kind(TOK_PERIOD) && !at_kind(TOK_EOF) && !P.recovering) {
        if (accept_word("assign")) {
            accept_word("to");
            accept_word("using");
            if (at_kind(TOK_STRING))
                f->assign_name = next_token().text;
            else if (at_kind(TOK_WORD)) {
                token t = next_token();
                if (!strcmp(t.text, "external") || !strcmp(t.text, "dynamic")) {
                    if (!at_kind(TOK_WORD) && !at_kind(TOK_STRING)) {
                        syntax_error();
                        break;
                    }
                    t = next_token();
                }
                f->assign_name = t.text;
                if (t.kind == TOK_WORD && !is_reserved(t.text)) {
                    f->assign_item_name = xcalloc(1, sizeof *f->assign_item_name);
                    f->assign_item_name->name = t.text;
                    f->assign_item_name->loc = t.loc;
                }
            } else
                syntax_error();
            /* Further device names (ASSIGN TO DISK "name") take the last. */
            while (at_kind(TOK_STRING))
                f->assign_name = next_token().text;
            continue;
        }
        if (accept_word("organization")) {
            accept_word("is");
            continue;
        }
        if (accept_word("line")) {
            accept_word("sequential");
            f->organization = ORG_LINE_SEQUENTIAL;
            continue;
        }
        if (accept_word("record")) {
            if (accept_word("delimiter")) {
                accept_word("is");
                next_token();
                continue;
            }
            accept_word("key");
            accept_word("is");
            file_key *key = xcalloc(1, sizeof *key);
            key->name = parse_qualname();
            if (accept_word("with") || at_word("duplicates")) {
                expect_word("duplicates");
                /* COBOL-85 keeps the prime record key unique: only an alternate key takes duplicates. */
                error_at(P.last.loc, "the RECORD KEY takes no WITH DUPLICATES: only an ALTERNATE RECORD KEY does");
            }
            /* The RECORD KEY is keys[0], whether it comes before or after the
             * ALTERNATE RECORD KEYs. */
            if (f->keys.count && !((file_key *)VEC_AT(f->keys, 0))->name.name)
                f->keys.items[0] = key;
            else
                vec_push(&f->keys, key);
            f->organization = f->organization == ORG_SEQUENTIAL ? ORG_INDEXED : f->organization;
            continue;
        }
        if (accept_word("alternate")) {
            accept_word("record");
            accept_word("key");
            accept_word("is");
            file_key *key = xcalloc(1, sizeof *key);
            key->name = parse_qualname();
            if (accept_word("with") || at_word("duplicates")) {
                expect_word("duplicates");
                key->duplicates = true;
            }
            if (!f->keys.count)
                vec_push(&f->keys, xcalloc(1, sizeof(file_key)));
            vec_push(&f->keys, key);
            continue;
        }
        if (accept_word("sequential")) {
            f->organization = ORG_SEQUENTIAL;
            continue;
        }
        if (accept_word("relative")) {
            if (at_word("key") || at_user_word()) {
                accept_word("key");
                accept_word("is");
                f->relative_key_name = new_qualname();
            }
            f->organization = ORG_RELATIVE;
            continue;
        }
        if (accept_word("indexed")) {
            f->organization = ORG_INDEXED;
            continue;
        }
        if (accept_word("access")) {
            accept_word("mode");
            accept_word("is");
            if (accept_word("sequential"))
                f->access = COB_ACCESS_SEQUENTIAL;
            else if (accept_word("random"))
                f->access = COB_ACCESS_RANDOM;
            else if (accept_word("dynamic"))
                f->access = COB_ACCESS_DYNAMIC;
            else
                syntax_error();
            if (at_word("relative") && (at_word_n(1, "key") || (peek(1)->kind == TOK_WORD && !is_reserved(peek(1)->text)))) {
                next_token();
                accept_word("key");
                accept_word("is");
                f->relative_key_name = new_qualname();
            }
            continue;
        }
        if (accept_word("file")) {
            expect_word("status");
            accept_word("is");
            f->status_name = new_qualname();
            continue;
        }
        if (accept_word("status")) {
            accept_word("is");
            f->status_name = new_qualname();
            continue;
        }
        if (accept_word("reserve")) {
            next_token();
            if (!accept_word("areas"))
                accept_word("area");
            continue;
        }
        if (accept_word("padding")) {
            accept_word("character");
            accept_word("is");
            next_token();
            continue;
        }
        if (accept_word("lock") || accept_word("sharing")) {
            while (!at_kind(TOK_PERIOD) && !at_kind(TOK_EOF) && !at_word("assign") && !at_word("organization") && !at_word("access") &&
                   !at_word("file") && !at_word("record") && !at_word("status"))
                next_token();
            continue;
        }
        syntax_error();
    }
    expect_period();
}

/* The names of SELECT clauses, resolved once the data division is known. */
void resolve_file_names(program *prog)
{
    for (size_t i = 0; i < prog->files.count; i++) {
        file_def *f = VEC_AT(prog->files, i);
        if (f->is_special)
            continue;
        if (f->assign_item_name) {
            data_item *item = find_item(prog, f->assign_item_name, f->file_id_item);
            if (item && item->level != 88)
                f->assign_item = item;
        }
        if (f->status_name)
            f->status = resolve_item(prog, f->status_name);
        if (f->relative_key_name)
            f->relative_key = resolve_item(prog, f->relative_key_name);
        for (size_t k = 0; k < f->keys.count; k++) {
            file_key *key = VEC_AT(f->keys, k);
            if (key->name.name)
                key->item = resolve_item(prog, &key->name);
            else if (k == 0)
                error_at(f->loc, "the indexed file '%s' has ALTERNATE RECORD KEY but no RECORD KEY", f->name);
        }
        if (f->depending_name)
            f->depending = resolve_item(prog, f->depending_name);
        if (f->organization == ORG_INDEXED && !f->keys.count && !f->is_sort)
            error_at(f->loc, "the indexed file '%s' needs a RECORD KEY", f->name);
        if (!f->records.count && !f->is_special)
            error_at(f->loc, "file '%s' has no FD entry", f->name);
    }
    for (size_t i = 0; i < prog->mnemonics.count; i++) {
        mnemonic *m = VEC_AT(prog->mnemonics, i);
        if (strcmp(m->device, "printer") == 0 || strcmp(m->device, "syslst") == 0 || strcmp(m->device, "syslist") == 0) {
            file_def *f = xcalloc(1, sizeof *f);
            f->name = m->name;
            f->loc = prog->loc;
            f->program = prog;
            f->organization = ORG_LINE_SEQUENTIAL;
            f->is_special = true;
            f->is_printer = true;
            f->record_size = 0;
            m->file = f;
            vec_push(&prog->files, f);
        }
    }
}

static file_def *parse_fd(bool sort)
{
    location loc = next_token().loc;
    char *name = expect_name("a file name");
    if (!name) {
        skip_to_period();
        return NULL;
    }
    file_def *f = file_named(name);
    if (!f) {
        if (!sort) {
            error_at(loc, "file '%s' has no SELECT", name);
            f = xcalloc(1, sizeof *f);
            f->name = name;
            f->program = P.prog;
        } else {
            f = xcalloc(1, sizeof *f);
            f->name = name;
            f->loc = loc;
            f->program = P.prog;
            vec_push(&P.prog->files, f);
            symtab_add_file(P.prog, f);
        }
    }
    f->is_sort = sort;
    while (!at_kind(TOK_PERIOD) && !at_kind(TOK_EOF) && !P.recovering) {
        if (accept_word("is")) {
            continue;
        }
        if (accept_word("global")) {
            f->is_global = true;
            continue;
        }
        if (accept_word("external")) {
            f->is_external = true;
            continue;
        }
        if (accept_word("block")) {
            accept_word("contains");
            parse_integer("BLOCK CONTAINS");
            if (accept_word("to"))
                parse_integer("BLOCK CONTAINS");
            if (!accept_word("records"))
                accept_word("characters");
            continue;
        }
        if (accept_word("record")) {
            if (accept_word("is") || at_word("varying")) {
                expect_word("varying");
                accept_word("in");
                accept_word("size");
                f->record_varying = true;
                if (accept_word("from") || at_kind(TOK_NUMBER))
                    f->record_min = parse_integer("RECORD VARYING");
                if (accept_word("to"))
                    f->record_max = parse_integer("RECORD VARYING");
                accept_word("characters");
                if (accept_word("depending")) {
                    accept_word("on");
                    f->depending_name = new_qualname();
                }
                continue;
            }
            accept_word("contains");
            int first = parse_integer("RECORD CONTAINS");
            if (accept_word("to")) {
                f->record_min = first;
                f->record_max = parse_integer("RECORD CONTAINS");
                f->record_varying = true;
            } else {
                f->record_min = first;
                f->record_max = first;
            }
            accept_word("characters");
            continue;
        }
        if (accept_word("label")) {
            if (!accept_word("records"))
                accept_word("record");
            if (!accept_word("are"))
                accept_word("is");
            if (!accept_word("standard") && !accept_word("omitted"))
                while (at_user_word())
                    next_token();
            continue;
        }
        if (accept_word("value")) {
            expect_word("of");
            while (at_kind(TOK_WORD) && !at_word("data") && !at_word("record") && !at_word("label") && !at_word("block") &&
                   !at_word("linage") && !at_word("code-set")) {
                token what = next_token();
                accept_word("is");
                bool file_id = !strcmp(what.text, "file-id") || !strcmp(what.text, "id");
                if (at_kind(TOK_STRING)) {
                    token value = next_token();
                    if (file_id)
                        f->file_id = value.text;
                } else if (file_id && at_user_word()) {
                    /* The item's value, its blanks trimmed, is the file's name at OPEN (as for ASSIGN TO data-name). */
                    f->file_id = NULL;
                    f->file_id_item = true;
                    f->assign_item_name = xcalloc(1, sizeof *f->assign_item_name);
                    *f->assign_item_name = parse_qualname();
                } else if (at_kind(TOK_WORD) || at_kind(TOK_NUMBER))
                    next_token();
            }
            continue;
        }
        if (accept_word("data")) {
            if (!accept_word("records"))
                accept_word("record");
            if (!accept_word("are"))
                accept_word("is");
            while (at_user_word())
                next_token();
            continue;
        }
        if (accept_word("recording")) {
            accept_word("mode");
            accept_word("is");
            next_token();
            continue;
        }
        if (accept_word("code-set")) {
            accept_word("is");
            next_token();
            continue;
        }
        if (accept_word("linage")) {
            error_at(P.last.loc, "LINAGE is not supported");
            skip_to_period();
            return f;
        }
        syntax_error();
    }
    expect_period();
    return f;
}

static usage parse_usage_word(void)
{
    static const struct {
        const char *word;
        usage usage;
    } words[] = {
        { "display", USAGE_DISPLAY },
        { "binary", USAGE_BINARY },
        { "comp", USAGE_BINARY },
        { "computational", USAGE_BINARY },
        { "comp-4", USAGE_BINARY },
        { "computational-4", USAGE_BINARY },
        { "comp-5", USAGE_COMP5 },
        { "computational-5", USAGE_COMP5 },
        { "comp-3", USAGE_PACKED },
        { "computational-3", USAGE_PACKED },
        { "packed-decimal", USAGE_PACKED },
        { "comp-1", USAGE_FLOAT },
        { "computational-1", USAGE_FLOAT },
        { "comp-2", USAGE_DOUBLE },
        { "computational-2", USAGE_DOUBLE },
        { "index", USAGE_INDEX },
        { "pointer", USAGE_POINTER },
    };
    for (size_t i = 0; i < sizeof words / sizeof words[0]; i++)
        if (accept_word(words[i].word))
            return words[i].usage;
    return USAGE_NONE;
}

static void parse_value_list(data_item *item)
{
    if (!accept_word("is"))
        accept_word("are");
    bool any = false;
    while (at_literal()) {
        value_range *range = xcalloc(1, sizeof *range);
        range->from = parse_literal();
        if (accept_word("thru") || accept_word("through")) {
            range->thru = parse_literal();
            range->has_thru = true;
        }
        vec_push(&item->condition_values, range);
        any = true;
    }
    if (!any)
        syntax_error();
    if (accept_word("when")) {
        accept_word("set");
        accept_word("to");
        expect_word("false");
        accept_word("is");
        item->false_value = parse_literal();
        item->has_false_value = true;
    }
}

/* The screen clauses that are flags (COB_SCREEN_*), and their synonyms. */
static const struct {
    const char *word;
    int flag;
} screen_flags[] = {
    { "highlight", COB_SCREEN_HIGHLIGHT }, { "lowlight", COB_SCREEN_LOWLIGHT }, { "reverse-video", COB_SCREEN_REVERSE },
    { "reverse", COB_SCREEN_REVERSE }, { "underline", COB_SCREEN_UNDERLINE }, { "blink", COB_SCREEN_BLINK },
    { "bell", COB_SCREEN_BELL }, { "beep", COB_SCREEN_BELL }, { "auto", COB_SCREEN_AUTO }, { "auto-skip", COB_SCREEN_AUTO },
    { "autoterminate", COB_SCREEN_AUTO }, { "secure", COB_SCREEN_SECURE }, { "no-echo", COB_SCREEN_SECURE },
    { "required", COB_SCREEN_REQUIRED }, { "empty-check", COB_SCREEN_REQUIRED }, { "full", COB_SCREEN_FULL },
    { "length-check", COB_SCREEN_FULL }, { "upper", COB_SCREEN_UPPER }, { "lower", COB_SCREEN_LOWER },
};

screen_info *new_screen_info(void)
{
    screen_info *info = xcalloc(1, sizeof *info);
    return info;
}

/* LINE or COLUMN [NUMBER] [IS] [PLUS | +] value: a literal written with a
 * '+' is a PLUS too. */
static expr *screen_place(screen_info *info, int plus_flag)
{
    accept_word("number");
    accept_word("is");
    if (accept_word("plus") || accept_kind(TOK_PLUS))
        info->flags |= plus_flag;
    expr *value = parse_expr();
    if (value && value->kind == EXPR_OPERAND && value->operand->kind == REF_LITERAL && value->operand->lit.text &&
        value->operand->lit.text[0] == '+')
        info->flags |= plus_flag;
    return value;
}

bool parse_screen_phrase(screen_info *info, bool statement)
{

    for (size_t i = 0; i < sizeof screen_flags / sizeof screen_flags[0]; i++) {
        if (accept_word(screen_flags[i].word)) {
            info->flags |= screen_flags[i].flag;
            return true;
        }
    }
    if (at_word("blank") && (at_word_n(1, "screen") || at_word_n(1, "line"))) {
        next_token();
        info->flags |= accept_word("screen") ? COB_SCREEN_BLANK_SCREEN : COB_SCREEN_BLANK_LINE;
        accept_word("line");
        return true;
    }
    if (accept_word("erase")) {
        if (accept_word("eol"))
            info->flags |= COB_SCREEN_ERASE_EOL;
        else if (accept_word("eos"))
            info->flags |= COB_SCREEN_ERASE_EOS;
        else {
            accept_word("screen");
            info->flags |= COB_SCREEN_BLANK_SCREEN;
        }
        return true;
    }
    if (accept_word("line")) {
        info->line = screen_place(info, COB_SCREEN_LINE_PLUS);
        return true;
    }
    if (accept_word("column") || accept_word("col")) {
        info->column = screen_place(info, COB_SCREEN_COLUMN_PLUS);
        return true;
    }
    if (accept_word("foreground-color") || accept_word("foreground-colour")) {
        accept_word("is");
        info->foreground = parse_expr();
        return true;
    }
    if (accept_word("background-color") || accept_word("background-colour")) {
        accept_word("is");
        info->background = parse_expr();
        return true;
    }
    if (accept_word("prompt")) {
        info->flags |= COB_SCREEN_PROMPT;
        accept_word("character");
        accept_word("is");
        if (at_literal()) {
            literal lit = parse_literal();
            size_t used;
            info->prompt = lit.length ? (int)cob_utf8_decode(lit.bytes, lit.length, &used) : 0;
        }
        return true;
    }
    if (!statement) {
        if (accept_word("from")) {
            info->from = parse_ref();
            return true;
        }
        if (accept_word("to")) {
            info->to = parse_item_ref();
            return true;
        }
        if (accept_word("using")) {
            info->from = info->to = parse_item_ref();
            return true;
        }
        return false;
    }
    if (accept_word("with"))
        return true;
    if (accept_word("at")) {
        if (!at_word("line") && !at_word("column") && !at_word("col"))
            info->position = parse_expr();
        return true;
    }
    if (accept_word("update")) {
        info->update = true;
        return true;
    }
    if (accept_word("timeout") || accept_word("time-out")) {
        accept_word("after");
        info->timeout = parse_expr();
        return true;
    }
    if (at_word("before") && at_word_n(1, "time")) {
        next_token();
        next_token();
        info->timeout = parse_expr();
        info->timeout_hundredths = true;
        return true;
    }
    return false;
}

/* A screen entry's clause word (such an entry has no name). */
static bool at_screen_clause(void)
{
    static const char *const words[] = { "line", "column", "col", "blank", "value", "pic", "picture", "foreground-color", "foreground-colour",
                                         "background-color", "background-colour", "erase", "prompt", "from", "to", "using", "usage",
                                         "justified", "just", NULL };
    for (int i = 0; words[i]; i++)
        if (at_word(words[i]))
            return true;
    for (size_t i = 0; i < sizeof screen_flags / sizeof screen_flags[0]; i++)
        if (at_word(screen_flags[i].word))
            return true;
    return false;
}

static data_item *parse_entry(int level, storage_section section)
{
    data_item *item = xcalloc(1, sizeof *item);
    item->level = level;
    item->section = section;
    item->program = P.prog;
    item->loc = P.last.loc;
    item->usage = USAGE_NONE;
    if (section == SECTION_SCREEN)
        item->screen = new_screen_info();
    if (accept_word("filler"))
        item->is_filler = true;
    else if (at_user_word() && !(section == SECTION_SCREEN && at_screen_clause())) {
        item->name = next_token().text;
        item->loc = P.last.loc;
    } else
        item->is_filler = true;

    if (level == 66) {
        expect_word("renames");
        item->renames_from = new_qualname();
        if (accept_word("thru") || accept_word("through"))
            item->renames_thru = new_qualname();
        expect_period();
        return item;
    }
    if (level == 88) {
        if (!accept_word("value"))
            expect_word("values");
        parse_value_list(item);
        expect_period();
        return item;
    }
    while (!at_kind(TOK_PERIOD) && !at_kind(TOK_EOF) && !P.recovering) {
        if (accept_word("redefines")) {
            qualname q = parse_qualname();
            item->redefines = xcalloc(1, sizeof(data_item));
            item->redefines->name = q.name;
            item->redefines->loc = q.loc;
            continue;
        }
        if (accept_word("pic") || accept_word("picture")) {
            accept_word("is");
            token pic = next_token();
            if (pic.kind != TOK_PICTURE) {
                syntax_error_at(&pic);
                break;
            }
            item->picture_text = pic.text;
            continue;
        }
        if (accept_word("usage")) {
            accept_word("is");
            item->usage = parse_usage_word();
            if (item->usage == USAGE_NONE)
                syntax_error();
            continue;
        }
        usage u = parse_usage_word();
        if (u != USAGE_NONE) {
            item->usage = u;
            continue;
        }
        if (accept_word("sign")) {
            accept_word("is");
            item->sign_clause = true;
            if (accept_word("leading"))
                item->sign_leading = true;
            else
                expect_word("trailing");
            if (accept_word("separate")) {
                item->sign_separate = true;
                accept_word("character");
            }
            continue;
        }
        if (at_word("leading") || at_word("trailing")) {
            item->sign_clause = true;
            item->sign_leading = next_token().text[0] == 'l';
            if (accept_word("separate")) {
                item->sign_separate = true;
                accept_word("character");
            }
            continue;
        }
        if (accept_word("occurs")) {
            location at = peek(0)->loc;
            int first = parse_integer("OCCURS");
            if (accept_word("to")) {
                item->occurs_min = first;
                item->occurs_max = parse_integer("OCCURS");
            } else {
                item->occurs_min = first;
                item->occurs_max = first;
            }
            /* Only the minimum of OCCURS ... TO may be 0. */
            if (item->occurs_max == 0 && !P.recovering)
                error_at(at, "OCCURS 0: a table has at least one occurrence");
            accept_word("times");
            if (accept_word("depending")) {
                accept_word("on");
                item->depending_name = new_qualname();
            }
            for (;;) {
                if (at_word("ascending") || at_word("descending")) {
                    bool ascending = next_token().text[0] == 'a';
                    accept_word("key");
                    accept_word("is");
                    while (at_user_word()) {
                        occurs_key *key = xcalloc(1, sizeof *key);
                        key->ascending = ascending;
                        key->name = parse_qualname();
                        vec_push(&item->keys, key);
                    }
                    continue;
                }
                if (accept_word("indexed")) {
                    accept_word("by");
                    while (at_user_word()) {
                        data_item *index = xcalloc(1, sizeof *index);
                        index->name = next_token().text;
                        index->loc = P.last.loc;
                        index->level = 1;
                        index->section = SECTION_SPECIAL;
                        index->program = P.prog;
                        index->usage = USAGE_INDEX;
                        index->is_index_name = true;
                        index->parent = NULL;
                        vec_push(&item->index_names, index);
                    }
                    continue;
                }
                break;
            }
            continue;
        }
        if (accept_word("sync") || accept_word("synchronized")) {
            item->synchronized = true;
            if (!accept_word("left"))
                accept_word("right");
            continue;
        }
        if (accept_word("just") || accept_word("justified")) {
            accept_word("right");
            item->justified = true;
            continue;
        }
        if (section == SECTION_SCREEN && at_word("blank") && (at_word_n(1, "screen") || at_word_n(1, "line")) &&
            parse_screen_phrase(item->screen, false))
            continue;
        if (accept_word("blank")) {
            accept_word("when");
            if (!accept_word("zero") && !accept_word("zeros"))
                expect_word("zeroes");
            item->blank_zero = true;
            continue;
        }
        if (accept_word("value")) {
            accept_word("is");
            if (!at_literal()) {
                syntax_error();
                break;
            }
            item->value = parse_literal();
            item->has_value = true;
            continue;
        }
        if (at_word("is") && (at_word_n(1, "global") || at_word_n(1, "external"))) {
            next_token();
            continue;
        }
        if (accept_word("global")) {
            item->is_global = true;
            continue;
        }
        if (accept_word("external")) {
            item->is_external = true;
            continue;
        }
        if (section == SECTION_SCREEN && parse_screen_phrase(item->screen, false))
            continue;
        syntax_error();
    }
    if (P.recovering)
        skip_to_period();
    else
        expect_period();
    return item;
}

static void attach_index_names(data_item *item)
{
    for (size_t i = 0; i < item->index_names.count; i++) {
        data_item *index = VEC_AT(item->index_names, i);
        index->record = index;
        symtab_add_item(item->program, index);
    }
}

/* Entries of one section, by level number, until the next section or
 * division header. */
static void parse_entries(storage_section section, file_def *file)
{
    data_item *stack[LEVELS_MAX];
    int depth = 0;
    data_item *last88_parent = NULL;
    while (at_kind(TOK_NUMBER)) {
        token number = next_token();
        int level = atoi(number.text);
        bool valid = (level >= 1 && level <= 49) || level == 66 || level == 77 || level == 88;
        if (!valid || strchr(number.text, '.')) {
            error_at(number.loc, "invalid level number '%s'", number.text);
            skip_to_period();
            continue;
        }
        data_item *item = parse_entry(level, section);
        item->loc = number.loc;
        if (level == 88) {
            data_item *owner = depth ? stack[depth - 1] : last88_parent;
            if (!owner) {
                error_at(number.loc, "a level-88 entry needs a conditional variable before it");
                continue;
            }
            item->parent = owner;
            if (!owner->first_child)
                owner->first_child = item;
            else
                owner->last_child->next_sibling = item;
            owner->last_child = item;
            symtab_add_item(P.prog, item);
            continue;
        }
        if (level == 66) {
            if (!last88_parent) {
                error_at(number.loc, "a level-66 entry follows a record");
                continue;
            }
            item->parent = NULL;
            item->record = last88_parent;
            item->file = file;
            vec_push(&P.prog->records, item);
            symtab_add_item(P.prog, item);
            continue;
        }
        if (level == 1 || level == 77) {
            depth = 0;
            item->file = file;
            if (level == 77 && (section == SECTION_FILE)) {
                error_at(number.loc, "a level-77 item is not allowed in the FILE SECTION");
            }
            if (file)
                vec_push(&file->records, item);
            vec_push(&P.prog->records, item);
            symtab_add_item(P.prog, item);
            attach_index_names(item);
            stack[depth++] = item;
            last88_parent = item;
            if (level == 77)
                item->level = 1;
            continue;
        }
        while (depth > 0 && stack[depth - 1]->level >= level)
            depth--;
        if (depth == 0) {
            error_at(number.loc, "level %d has no record above it", level);
            continue;
        }
        data_item *parent = stack[depth - 1];
        /* A level below the one before it closes items: it must be the level of the items it then follows (ISO 1989:
         * the level of an open entry), not one between (03 after 05 and 10 under an 01 whose items are 05). */
        const data_item *sibling = parent->last_child;
        if (sibling && sibling->level != 88 && sibling->level != level) {
            error_at(number.loc, "level %d matches no open level (the items it follows are level %d)", level, sibling->level);
            continue;
        }
        if (parent->picture_text) {
            error_at(number.loc, "'%s' has a PICTURE: it cannot have subordinate items", parent->name ? parent->name : "FILLER");
            continue;
        }
        item->parent = parent;
        item->file = file;
        if (!parent->first_child)
            parent->first_child = item;
        else
            parent->last_child->next_sibling = item;
        parent->last_child = item;
        symtab_add_item(P.prog, item);
        attach_index_names(item);
        if (depth < (int)(sizeof stack / sizeof stack[0]))
            stack[depth++] = item;
        last88_parent = stack[0];
    }
}

static bool at_section(const char *name)
{
    return at_word(name) && at_word_n(1, "section");
}

void parse_data_division(void)
{
    for (;;) {
        if (at_section("file")) {
            next_token();
            next_token();
            expect_period();
            while (at_word("fd") || at_word("sd")) {
                bool sort = at_word("sd");
                file_def *f = parse_fd(sort);
                if (f)
                    parse_entries(SECTION_FILE, f);
            }
            continue;
        }
        if (at_section("working-storage")) {
            next_token();
            next_token();
            expect_period();
            parse_entries(SECTION_WORKING, NULL);
            continue;
        }
        if (at_section("local-storage")) {
            next_token();
            next_token();
            expect_period();
            parse_entries(SECTION_LOCAL, NULL);
            continue;
        }
        if (at_section("linkage")) {
            next_token();
            next_token();
            expect_period();
            parse_entries(SECTION_LINKAGE, NULL);
            continue;
        }
        if (at_section("screen")) {
            next_token();
            next_token();
            expect_period();
            parse_entries(SECTION_SCREEN, NULL);
            continue;
        }
        if (at_section("communication") || at_section("report")) {
            error_at(peek(0)->loc, "the %s SECTION is not supported", peek(0)->text);
            next_token();
            next_token();
            while (!at_kind(TOK_EOF) && !(at_word("procedure") && at_word_n(1, "division")) &&
                   !(peek(1)->kind == TOK_WORD && !strcmp(peek(1)->text, "section")))
                next_token();
            continue;
        }
        break;
    }
    if (!at_kind(TOK_EOF) && !at_division("procedure") && !(at_word("end") && at_word_n(1, "program")) && !at_identification()) {
        syntax_error();
        while (!at_kind(TOK_EOF) && !at_division("procedure"))
            next_token();
        P.recovering = false;
    }
}
