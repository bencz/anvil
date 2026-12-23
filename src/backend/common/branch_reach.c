#include "branch_reach.h"

#include <stdlib.h>
#include <string.h>

struct anvil_branch_reach_site {
    size_t at, length;            /* the printed line */
    size_t far_at, far_length;    /* its replacement, in `far` */
    anvil_mir_block_t target;
    size_t label;                 /* the target's, in `labels` */
    size_t range;
    size_t growth;                /* the bytes its replacement adds */
    size_t bytes;                 /* where it starts, before any replacement */
    size_t shift;                 /* the bytes replaced sites before it add */
    bool replaced;
};

struct anvil_branch_reach_label {
    anvil_mir_block_t block;
    size_t at;
    size_t bytes;
};

void anvil_branch_reach_init(anvil_branch_reach_t *reach)
{
    memset(reach, 0, sizeof(*reach));
    anvil_strbuf_init(&reach->far);
    reach->failed = reach->far.failed;
}

void anvil_branch_reach_destroy(anvil_branch_reach_t *reach)
{
    free(reach->sites);
    free(reach->labels);
    free(reach->label_shift);
    anvil_strbuf_destroy(&reach->far);
    memset(reach, 0, sizeof(*reach));
}

static bool grow(void **items, size_t *cap, size_t count, size_t size)
{
    if (count < *cap)
        return true;
    size_t next = *cap ? *cap * 2 : 16;
    void *grown = realloc(*items, next * size);
    if (!grown)
        return false;
    *items = grown;
    *cap = next;
    return true;
}

static void add_label(anvil_branch_reach_t *reach, anvil_mir_block_t block, size_t at, size_t bytes)
{
    if (reach->failed || !grow((void **)&reach->labels, &reach->labels_cap, reach->num_labels, sizeof(*reach->labels))) {
        reach->failed = true;
        return;
    }
    reach->labels[reach->num_labels++] = (anvil_branch_reach_label_t){.block = block, .at = at, .bytes = bytes};
}

void anvil_branch_reach_add_label(anvil_branch_reach_t *reach, anvil_mir_block_t block, size_t at)
{
    reach->measured = true;
    add_label(reach, block, at, 0);
}

void anvil_branch_reach_add_counted_label(anvil_branch_reach_t *reach, anvil_mir_block_t block, size_t at, size_t bytes)
{
    reach->counted = true;
    add_label(reach, block, at, bytes);
}

void anvil_branch_reach_add_site(anvil_branch_reach_t *reach, const anvil_strbuf_t *code, size_t at, size_t test_length, anvil_mir_block_t target,
                                 size_t range, const char *opposite, const char *jump, const char *label_prefix, const char *function, size_t index)
{
    /* "\t" test label "\n" */
    if (reach->failed || code->failed || at + 1 + test_length >= code->len || code->data[code->len - 1] != '\n' || !opposite ||
        !grow((void **)&reach->sites, &reach->sites_cap, reach->num_sites, sizeof(*reach->sites))) {
        reach->failed = true;
        return;
    }
    const char *label = code->data + at + 1 + test_length;
    int label_length = (int)(code->data + code->len - 1 - label);
    size_t far_at = reach->far.len;
    anvil_strbuf_appendf(&reach->far, "\t%s%s%s_reach_%zu\n\t%s%.*s\n%s%s_reach_%zu:\n", opposite, label_prefix, function, index, jump, label_length, label,
                         label_prefix, function, index);
    if (reach->far.failed) {
        reach->failed = true;
        return;
    }
    reach->measured = true;
    reach->sites[reach->num_sites++] = (anvil_branch_reach_site_t){
        .at = at, .length = code->len - at, .far_at = far_at, .far_length = reach->far.len - far_at, .target = target, .range = range};
}

void anvil_branch_reach_add_counted_site(anvil_branch_reach_t *reach, const anvil_strbuf_t *code, size_t at, size_t bytes, anvil_mir_block_t target,
                                         size_t range, const char *far, size_t growth)
{
    if (reach->failed || code->failed || at >= code->len || code->data[code->len - 1] != '\n' || !far ||
        !grow((void **)&reach->sites, &reach->sites_cap, reach->num_sites, sizeof(*reach->sites))) {
        reach->failed = true;
        return;
    }
    size_t far_at = reach->far.len;
    anvil_strbuf_append(&reach->far, far);
    if (reach->far.failed) {
        reach->failed = true;
        return;
    }
    reach->counted = true;
    reach->sites[reach->num_sites++] = (anvil_branch_reach_site_t){.at = at,
                                                                   .length = code->len - at,
                                                                   .far_at = far_at,
                                                                   .far_length = reach->far.len - far_at,
                                                                   .target = target,
                                                                   .range = range,
                                                                   .growth = growth,
                                                                   .bytes = bytes};
}

/* The most bytes a printed line assembles to. */
static size_t line_bytes(const anvil_branch_reach_t *reach, const char *line, size_t length, unsigned width)
{
    if (length < 2 || line[0] != '\t')
        return 0;  /* a label, a comment or an empty line */
    if (line[1] != '.')
        return reach->instruction_bytes ? reach->instruction_bytes(line, length, width) : width;
    static const char align[] = "\t.p2align ";
    if (length > sizeof(align) - 1 && memcmp(line, align, sizeof(align) - 1) == 0) {
        unsigned power = (unsigned)strtoul(line + sizeof(align) - 1, NULL, 10);
        size_t boundary = power < 16 ? (size_t)1 << power : 0;
        return boundary > width ? boundary - width : 0;
    }
    return 0;
}

/* Where each site and label starts in bytes, over the text as printed:
 * both lists are in printing order. */
static void measure(anvil_branch_reach_t *reach, const anvil_strbuf_t *code, unsigned width)
{
    size_t offset = 0, bytes = 0, site = 0, label = 0;
    while (site < reach->num_sites || label < reach->num_labels) {
        bool take_site = label >= reach->num_labels || (site < reach->num_sites && reach->sites[site].at < reach->labels[label].at);
        size_t at = take_site ? reach->sites[site].at : reach->labels[label].at;
        while (offset < at) {
            const char *end = memchr(code->data + offset, '\n', code->len - offset);
            size_t length = end ? (size_t)(end - (code->data + offset)) : code->len - offset;
            bytes += line_bytes(reach, code->data + offset, length, width);
            offset += length + 1;
        }
        if (take_site)
            reach->sites[site++].bytes = bytes;
        else
            reach->labels[label++].bytes = bytes;
    }
}

/* What the sites replaced so far add before each site and label: both
 * lists are in printing order. */
static void shift(anvil_branch_reach_t *reach)
{
    size_t added = 0, site = 0;
    for (size_t l = 0; l <= reach->num_labels; l++) {
        size_t until = l < reach->num_labels ? reach->labels[l].at : SIZE_MAX;
        for (; site < reach->num_sites && reach->sites[site].at < until; site++) {
            reach->sites[site].shift = added;
            added += reach->sites[site].replaced ? reach->sites[site].growth : 0;
        }
        if (l < reach->num_labels)
            reach->label_shift[l] = added;
    }
}

static bool find_label(const anvil_branch_reach_t *reach, anvil_mir_block_t block, size_t *label)
{
    for (size_t l = 0; l < reach->num_labels; l++) {
        if (reach->labels[l].block == block) {
            *label = l;
            return true;
        }
    }
    return false;
}

bool anvil_branch_reach_apply(anvil_branch_reach_t *reach, anvil_strbuf_t *code, unsigned width)
{
    if (reach->failed || code->failed || (reach->counted && (reach->measured || width)) || (reach->measured && !width))
        return false;
    if (!reach->num_sites)
        return true;
    for (size_t s = 0; s < reach->num_sites; s++)
        if (!find_label(reach, reach->sites[s].target, &reach->sites[s].label))
            return false;
    reach->label_shift = calloc(reach->num_labels ? reach->num_labels : 1, sizeof(*reach->label_shift));
    if (!reach->label_shift)
        return false;
    if (width) {
        measure(reach, code, width);
        /* The far form adds the unconditional branch. */
        for (size_t s = 0; s < reach->num_sites; s++)
            reach->sites[s].growth = width;
    }
    /* Replacing a branch only lengthens distances, so this ends. */
    bool changed = true;
    while (changed) {
        changed = false;
        shift(reach);
        for (size_t s = 0; s < reach->num_sites; s++) {
            anvil_branch_reach_site_t *site = &reach->sites[s];
            if (site->replaced)
                continue;
            size_t from = site->bytes + site->shift, to = reach->labels[site->label].bytes + reach->label_shift[site->label];
            size_t distance = from > to ? from - to : to - from;
            if (distance + width > site->range) {
                site->replaced = true;
                changed = true;
            }
        }
    }

    anvil_strbuf_t rewritten;
    anvil_strbuf_init(&rewritten);
    size_t copied = 0;
    for (size_t s = 0; s < reach->num_sites; s++) {
        const anvil_branch_reach_site_t *site = &reach->sites[s];
        if (!site->replaced)
            continue;
        anvil_strbuf_appendf(&rewritten, "%.*s%.*s", (int)(site->at - copied), code->data + copied, (int)site->far_length, reach->far.data + site->far_at);
        copied = site->at + site->length;
    }
    if (!copied) {
        anvil_strbuf_destroy(&rewritten);
        return true;
    }
    anvil_strbuf_appendf(&rewritten, "%.*s", (int)(code->len - copied), code->data + copied);
    if (rewritten.failed) {
        anvil_strbuf_destroy(&rewritten);
        return false;
    }
    anvil_strbuf_destroy(code);
    *code = rewritten;
    return true;
}

bool anvil_branch_reach_replaced(const anvil_branch_reach_t *reach, size_t index, anvil_mir_block_t *target)
{
    if (index >= reach->num_sites || !reach->sites[index].replaced)
        return false;
    *target = reach->sites[index].target;
    return true;
}
