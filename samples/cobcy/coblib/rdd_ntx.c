/* Clipper's NTX index files, ported from the xbase runtime (runtime/src/rdd/ntx.c): a B-tree of 1024-byte pages whose
 * entries are a key (bytes compared as they are; reversed for a descending index) and a record number.  Every binary
 * field is little-endian:
 *
 *   page 0, the header: 0-1 the signature (6; 7 with a FOR condition), 2-3 a counter of changes, 4-7 the root page's
 *     offset, 8-11 the first free page's (0: none), 12-13 an entry's size (the key's length and 8), 14-15 the key's
 *     length, 16-17 its decimals, 18-19 the entries a page holds at most, 20-21 half of that, 22-277 the key
 *     expression's text, 278 1 for a unique index, 280 1 for a descending one, 282-537 the FOR condition's text;
 *     1016-1023 xbase's 64-bit counter of changes, which goes up with the 2-byte one; zeros elsewhere;
 *   every other page: 0-1 its entry count n, then max + 1 offsets (2 bytes) in the page of its entries in order, then
 *     of its free slots.  An entry is the offset of the page of the keys before it (0 in a leaf), the record number
 *     and the key; the one after the last (at offset n) holds only the page of the keys after all the others;
 *   a free page has count 0, and in its only entry's page offset the next free page (0 ends the list).
 *
 * A page holds at most floor(1022 / (entry size + 2)) - 1 entries, made even; every page but the root holds one or
 * more, every leaf is at one depth.  Entries of equal keys keep the order they were added in, as Clipper's do. */
#include "rdd_internal.h"

enum {
    NTX_SIGNATURE = 6,
    NTX_SIGNATURE_CONDITION = 7,
    NTX_VERSION = 2,
    NTX_ROOT = 4,
    NTX_FREE = 8,
    NTX_ENTRY_SIZE = 12,
    NTX_KEY_LENGTH = 14,
    NTX_KEY_DECIMALS = 16,
    NTX_MAX = 18,
    NTX_HALF = 20,
    /* The header's bytes a flush writes: signature, counter, root, free list. */
    NTX_COUNTS = 12,
    NTX_KEY_TEXT = 22,
    NTX_UNIQUE = 278,
    NTX_DESCENDING = 280,
    NTX_GENERATION = 1016,
    /* The page offset and the record number before the key. */
    NTX_ENTRY_HEAD = COB_RDD_NTX_ENTRY_HEAD,
    /* A page's entry count, each of its offsets of entries (2 bytes each), an entry's child page offset (4 bytes,
     * the record number after it). */
    NTX_COUNT = 2,
    NTX_SLOT = 2,
    NTX_CHILD = 4,
    NTX_PAGE = COB_RDD_NTX_PAGE,
    NTX_DEPTH = COB_RDD_NTX_DEPTH
};

typedef cob_rdd_ntx ntx;
typedef cob_rdd_ntx_page page;

static uint32_t count(const unsigned char *b)
{
    return cob_get_le16(b);
}

/* Where in a page the offset of its entry i is. */
static size_t slot_of(uint32_t i)
{
    return NTX_COUNT + NTX_SLOT * (size_t)i;
}

static unsigned char *entry(unsigned char *b, uint32_t i)
{
    return b + cob_get_le16(b + slot_of(i));
}

static uint32_t child(unsigned char *b, uint32_t i)
{
    return cob_get_le32(entry(b, i));
}

static uint32_t record_of(unsigned char *b, uint32_t i)
{
    return cob_get_le32(entry(b, i) + NTX_CHILD);
}

static unsigned char *key_of(unsigned char *b, uint32_t i)
{
    return entry(b, i) + NTX_ENTRY_HEAD;
}

static int compare_keys(const ntx *x, const unsigned char *a, const unsigned char *b, uint32_t length)
{
    int c = cob_rdd_compare(a, b, length);
    return x->descending ? -c : c;
}

/* (key, record) against entry i of a page. */
static int compare_entry(const ntx *x, const unsigned char *key, uint32_t record, unsigned char *b, uint32_t i)
{
    int c = compare_keys(x, key, key_of(b, i), x->key_length);
    if (c)
        return c;
    uint32_t r = record_of(b, i);
    return record < r ? -1 : record > r;
}

static uint32_t max_entries(uint32_t entry_size)
{
    uint32_t max = (NTX_PAGE - NTX_COUNT) / (entry_size + NTX_SLOT) - 1;
    return max & ~1u;
}

/* An empty page: its offsets in order. */
static void clear_page(const ntx *x, unsigned char *b)
{
    cob_fill(b, 0, NTX_PAGE);
    for (uint32_t i = 0; i <= x->max; i++)
        cob_put_le16(b + slot_of(i), (uint16_t)(x->base + i * x->entry_size));
}

/* Writes `n` entries (and the one after them, n + 1 in all, entry_size bytes each from `source`) into a page, its
 * offsets in order. */
static void store(const ntx *x, unsigned char *b, const unsigned char *source, uint32_t n)
{
    clear_page(x, b);
    cob_put_le16(b, (uint16_t)n);
    cob_copy(b + x->base, source, (size_t)(n + 1) * x->entry_size);
    cob_fill(b + x->base + (size_t)n * x->entry_size + NTX_CHILD, 0, x->entry_size - NTX_CHILD);
}

/* Copies a page's entries (and the one after them) to `target`: their count. */
static uint32_t load(const ntx *x, unsigned char *b, unsigned char *target)
{
    uint32_t n = count(b);
    for (uint32_t i = 0; i <= n; i++)
        cob_copy(target + (size_t)i * x->entry_size, entry(b, i), x->entry_size);
    return n;
}

static void set_shape(ntx *x, uint32_t key_length)
{
    x->key_length = key_length;
    x->entry_size = key_length + NTX_ENTRY_HEAD;
    x->max = max_entries(x->entry_size);
    x->half = x->max / 2;
    x->base = NTX_COUNT + NTX_SLOT * (x->max + 1);
}

/* Whether a header (of a file `end` bytes long) is an NTX one: its sizes agree, its pages are in the file. */
static bool header_valid(const unsigned char *h, int64_t end)
{
    uint32_t signature = cob_get_le16(h);
    uint32_t key_length = cob_get_le16(h + NTX_KEY_LENGTH);
    uint32_t entry_size = cob_get_le16(h + NTX_ENTRY_SIZE);
    uint32_t max = cob_get_le16(h + NTX_MAX);
    uint32_t root = cob_get_le32(h + NTX_ROOT);
    uint32_t free_list = cob_get_le32(h + NTX_FREE);
    return (signature == NTX_SIGNATURE || signature == NTX_SIGNATURE_CONDITION) && key_length >= 1 &&
           key_length <= COB_RDD_KEY_MAX && entry_size == key_length + NTX_ENTRY_HEAD && max >= 2 &&
           max == max_entries(entry_size) && cob_get_le16(h + NTX_HALF) == max / 2 && root >= NTX_PAGE &&
           root % NTX_PAGE == 0 && root < end && free_list % NTX_PAGE == 0 && free_list < end && end <= UINT32_MAX;
}

/* Whether a page read from the file can be used: its count and offsets inside the page, and an entry in a page of the
 * tree but its root (of an empty tree). */
static bool page_valid(const ntx *x, const unsigned char *b, uint32_t offset, bool free)
{
    if (count(b) > x->max || (count(b) == 0 && !free && offset != x->root))
        return false;
    for (uint32_t i = 0; i <= x->max; i++) {
        uint32_t o = cob_get_le16(b + slot_of(i));
        if (o < x->base || o + x->entry_size > NTX_PAGE)
            return false;
    }
    return true;
}

static page *cache_find(ntx *x, uint32_t offset)
{
    for (uint32_t i = 0; i < COB_RDD_NTX_CACHE; i++)
        if (x->cache[i].offset == offset)
            return &x->cache[i];
    return NULL;
}

/* A slot for a page: a free one, else the one used longest ago that no operation holds (written first when it
 * changed).  NULL after an error. */
static page *cache_victim(ntx *x)
{
    page *oldest = NULL;
    for (uint32_t i = 0; i < COB_RDD_NTX_CACHE; i++) {
        page *p = &x->cache[i];
        if (p->offset == 0)
            return p;
        if (p->pins == 0 && (!oldest || p->used < oldest->used))
            oldest = p;
    }
    if (!oldest || (oldest->dirty && !cob_rdd_write_at(x->fd, oldest->offset, oldest->bytes, NTX_PAGE)))
        return NULL;
    oldest->offset = 0;
    oldest->dirty = false;
    return oldest;
}

static void place(ntx *x, page *p, uint32_t offset)
{
    p->offset = offset;
    p->pins = 1;
    p->dirty = false;
    p->used = ++x->clock;
}

/* During an operation: a page it reads, as it was before it, unless the log has it or the operation added it. */
static void remember(ntx *x, const page *p)
{
    if (!x->logging || p->offset >= x->saved_end)
        return;
    for (uint32_t i = 0; i < x->undo_count; i++)
        if (x->undo[i].offset == p->offset)
            return;
    if (x->undo_count == COB_RDD_NTX_UNDO) {
        x->undoable = false;
        return;
    }
    x->undo[x->undo_count].offset = p->offset;
    cob_copy(x->undo[x->undo_count].bytes, p->bytes, NTX_PAGE);
    x->undo_count++;
}

/* The page at `offset`, pinned (release it): a page of the tree, or of the free list (`free`). */
static page *get_page(ntx *x, uint32_t offset, bool free)
{
    if (offset < NTX_PAGE || offset % NTX_PAGE || offset >= x->end)
        return NULL;
    page *p = cache_find(x, offset);
    if (p) {
        p->pins++;
        p->used = ++x->clock;
        remember(x, p);
        return p;
    }
    p = cache_victim(x);
    if (!p || !cob_rdd_read_at(x->fd, offset, p->bytes, NTX_PAGE) || !page_valid(x, p->bytes, offset, free))
        return NULL;
    place(x, p, offset);
    remember(x, p);
    return p;
}

static page *get(ntx *x, uint32_t offset)
{
    return get_page(x, offset, false);
}

static void release(page *p)
{
    p->pins--;
}

static void touched(ntx *x, page *p)
{
    p->dirty = true;
    x->changed = true;
}

/* A page for new entries, empty and pinned: the first free one, else one at the end of the file. */
static page *new_page(ntx *x)
{
    page *p;
    if (x->free_list) {
        p = get_page(x, x->free_list, true);
        if (!p)
            return NULL;
        x->free_list = child(p->bytes, 0);
    } else {
        if (x->end > UINT32_MAX - NTX_PAGE)
            return NULL;
        p = cache_victim(x);
        if (!p)
            return NULL;
        place(x, p, x->end);
        x->end += NTX_PAGE;
    }
    clear_page(x, p->bytes);
    touched(x, p);
    x->header_dirty = true;
    return p;
}

static void free_page(ntx *x, page *p)
{
    clear_page(x, p->bytes);
    cob_put_le32(entry(p->bytes, 0), x->free_list);
    x->free_list = p->offset;
    touched(x, p);
    x->header_dirty = true;
}

static void put_header(const cob_rdd_ntx_info *info, uint32_t entry_size, uint32_t max, uint32_t root, unsigned char *h)
{
    cob_fill(h, 0, NTX_PAGE);
    cob_put_le16(h, NTX_SIGNATURE);
    cob_put_le16(h + NTX_VERSION, 1);
    cob_put_le32(h + NTX_ROOT, root);
    cob_put_le16(h + NTX_ENTRY_SIZE, (uint16_t)entry_size);
    cob_put_le16(h + NTX_KEY_LENGTH, (uint16_t)info->key_length);
    cob_put_le16(h + NTX_KEY_DECIMALS, (uint16_t)info->key_decimals);
    cob_put_le16(h + NTX_MAX, (uint16_t)max);
    cob_put_le16(h + NTX_HALF, (uint16_t)(max / 2));
    size_t length = info->expression ? cob_strlen(info->expression) : 0;
    cob_copy(h + NTX_KEY_TEXT, info->expression, length < COB_RDD_KEY_MAX ? length : COB_RDD_KEY_MAX);
    h[NTX_UNIQUE] = (unsigned char)info->unique;
    h[NTX_DESCENDING] = (unsigned char)info->descending;
}

/* The bulk build.  Entries stream in, in order, into a page per level: a page that is full when an entry comes is
 * finished (its offset given), and the entry goes up to the level above as the one after it.  At the end, from the
 * bottom, the last page of a level with fewer than half the entries takes, with the page before it and the entry
 * between them, an even share (the first page one more).  The last pages get their offsets from the bottom up; the
 * root is the top one's. */
typedef struct level {
    unsigned char *current;
    unsigned char *previous;
    /* The slot of each entry of `current`, in order (previous's: each in its own). */
    uint16_t *order;
    uint32_t in_current;
    uint32_t in_previous;
    /* 0: no page finished at this level yet. */
    uint32_t previous_offset;
} level;

typedef struct builder {
    const ntx *x;
    int fd;
    level levels[NTX_DEPTH];
    uint32_t level_count;
    /* The levels the build's memory holds. */
    uint32_t level_limit;
    /* The offset the next finished page gets. */
    uint32_t next;
    unsigned char *memory;
    unsigned char page[NTX_PAGE];
} builder;

static size_t level_bytes(const ntx *x)
{
    return 2 * (size_t)(x->max + 1) * x->entry_size + (size_t)(x->max + 1) * sizeof(uint16_t);
}

/* The levels a build of `entries` entries fills: a level sends one entry up for each max + 1 that come to it. */
static uint32_t levels_of(const ntx *x, uint32_t entries)
{
    uint32_t levels = 1;
    for (uint32_t n = entries; n > x->max && levels < NTX_DEPTH; n /= x->max + 1)
        levels++;
    return levels;
}

/* Writes a page of the build: `n` entries, every slot as the level's buffer holds it (a page shared at the end keeps
 * what its freed slots held, as the reference's pages do), the slots in `order` (NULL: each entry in its own). */
static bool write_entries(builder *b, uint32_t offset, const unsigned char *slots, const uint16_t *order, uint32_t n)
{
    const ntx *x = b->x;
    clear_page(x, b->page);
    cob_put_le16(b->page, (uint16_t)n);
    if (order)
        for (uint32_t i = 0; i <= x->max; i++)
            cob_put_le16(b->page + slot_of(i), (uint16_t)(x->base + order[i] * x->entry_size));
    cob_copy(b->page + x->base, slots, (size_t)(x->max + 1) * x->entry_size);
    return cob_rdd_write_at(b->fd, offset, b->page, NTX_PAGE);
}

static unsigned char *current_entry(const builder *b, const level *v, uint32_t i)
{
    return v->current + (size_t)v->order[i] * b->x->entry_size;
}

static level *level_at(builder *b, uint32_t l)
{
    if (l == b->level_count) {
        const ntx *x = b->x;
        level *v = &b->levels[b->level_count++];
        size_t size = (size_t)(x->max + 1) * x->entry_size;
        unsigned char *memory = b->memory + (size_t)l * level_bytes(x);
        v->current = memory;
        v->previous = memory + size;
        v->order = (uint16_t *)(void *)(memory + 2 * size);
        for (uint32_t i = 0; i <= x->max; i++)
            v->order[i] = (uint16_t)i;
        v->in_current = 0;
        v->in_previous = 0;
        v->previous_offset = 0;
    }
    return &b->levels[l];
}

/* Adds an entry (`e`: entry_size bytes, its page offset already set) to level `l`. */
static bool add(builder *b, uint32_t l, unsigned char *e)
{
    const ntx *x = b->x;
    while (l < b->level_limit) {
        level *v = level_at(b, l);
        if (v->in_current < x->max) {
            cob_copy(v->current + (size_t)v->in_current * x->entry_size, e, x->entry_size);
            v->in_current++;
            return true;
        }
        cob_put_le32(v->current + (size_t)v->in_current * x->entry_size, cob_get_le32(e));
        if (v->previous_offset && !write_entries(b, v->previous_offset, v->previous, NULL, v->in_previous))
            return false;
        unsigned char *t = v->previous;
        v->previous = v->current;
        v->current = t;
        v->in_previous = v->in_current;
        v->in_current = 0;
        cob_fill(v->current, 0, (size_t)(x->max + 1) * x->entry_size);
        if (b->next > UINT32_MAX - NTX_PAGE)
            return false;
        v->previous_offset = b->next;
        b->next += NTX_PAGE;
        cob_put_le32(e, v->previous_offset);
        l++;
    }
    return false;
}

/* The entry between the last two pages of level `l`: the last one added to a level above. */
static unsigned char *separator(builder *b, uint32_t l)
{
    uint32_t m = l + 1;
    while (b->levels[m].in_current == 0 && m + 1 < b->level_count)
        m++;
    return current_entry(b, &b->levels[m], b->levels[m].in_current - 1);
}

/* Shares the entries of the last two pages of level `l` evenly (the first page one more), as the reference lays it
 * out: the first page keeps its first entries where they are; the k entries that go to the second page (the first
 * page's last ones, then the one between the pages) take its free slots F .. F + k - 1, turned by F mod k (entry p
 * in slot F + (p - F) mod k), ahead of its own entries in the order. */
static void rebalance(builder *b, uint32_t l)
{
    const ntx *x = b->x;
    level *v = &b->levels[l];
    size_t es = x->entry_size;
    unsigned char *between = separator(b, l);
    uint32_t total = v->in_previous + 1 + v->in_current;
    uint32_t left = total / 2;
    if (left >= v->in_previous)
        return;
    uint32_t tail = v->in_previous - left - 1;
    uint32_t first_free = v->in_current + 1;
    uint32_t n = v->in_current;
    uint32_t k = tail + 1;
    uint32_t turn = first_free % k;
    uint16_t *o = v->order;
    for (uint32_t p = 0; p < k; p++) {
        uint32_t slot = first_free + (p + k - turn) % k;
        unsigned char *target = v->current + (size_t)slot * es;
        if (p < tail) {
            cob_copy(target, v->previous + (size_t)(left + 1 + p) * es, es);
        } else {
            cob_copy(target, between, es);
            cob_put_le32(target, cob_get_le32(v->previous + (size_t)v->in_previous * es));
        }
        *o++ = (uint16_t)slot;
    }
    for (uint32_t p = 0; p <= n; p++)
        *o++ = (uint16_t)p;
    for (uint32_t p = first_free + k; p <= x->max; p++)
        *o++ = (uint16_t)p;
    cob_copy(between + NTX_CHILD, v->previous + (size_t)left * es + NTX_CHILD, es - NTX_CHILD);
    v->in_previous = left;
    v->in_current = total - left - 1;
}

static bool build_levels(builder *b, const cob_rdd_ntx_info *info, const unsigned char *keys, const uint32_t *records,
                         const uint32_t *order, uint32_t entries)
{
    const ntx *x = b->x;
    unsigned char e[COB_RDD_KEY_MAX + NTX_ENTRY_HEAD];
    level_at(b, 0);
    for (uint32_t i = 0; i < entries; i++) {
        uint32_t at = order ? order[i] : i;
        cob_fill(e, 0, NTX_ENTRY_HEAD);
        cob_put_le32(e + NTX_CHILD, records[at]);
        cob_copy(e + NTX_ENTRY_HEAD, keys + (size_t)at * info->key_length, info->key_length);
        if (!add(b, 0, e))
            return false;
    }
    for (uint32_t l = 0; l + 1 < b->level_count; l++)
        if (b->levels[l].in_current < x->max / 2 && b->levels[l].previous_offset)
            rebalance(b, l);
    uint32_t root = 0;
    for (uint32_t l = 0; l < b->level_count; l++) {
        level *v = &b->levels[l];
        if (l > 0)
            cob_put_le32(current_entry(b, v, v->in_current), root);
        if (b->next > UINT32_MAX - NTX_PAGE)
            return false;
        root = b->next;
        b->next += NTX_PAGE;
        if ((v->previous_offset && !write_entries(b, v->previous_offset, v->previous, NULL, v->in_previous)) ||
            !write_entries(b, root, v->current, v->order, v->in_current))
            return false;
    }
    put_header(info, x->entry_size, x->max, root, b->page);
    return cob_rdd_write_at(b->fd, 0, b->page, NTX_PAGE);
}

size_t cob_rdd_ntx_build_memory(uint32_t key_length, uint32_t entries)
{
    ntx shape;
    set_shape(&shape, key_length);
    return sizeof(builder) + levels_of(&shape, entries) * level_bytes(&shape);
}

bool cob_rdd_ntx_build(const char *name, const cob_rdd_ntx_info *info, const unsigned char *keys, const uint32_t *records,
                       const uint32_t *order, uint32_t entries, void *work)
{
    if (info->key_length < 1 || info->key_length > COB_RDD_KEY_MAX)
        return false;
    ntx shape;
    set_shape(&shape, info->key_length);
    builder *b = work ? work : cob_os_alloc(cob_rdd_ntx_build_memory(info->key_length, entries));
    if (!b)
        return false;
    b->level_limit = levels_of(&shape, entries);
    b->x = &shape;
    b->memory = (unsigned char *)(b + 1);
    b->next = NTX_PAGE;
    b->level_count = 0;
    b->fd = cob_os_open(name, COB_OS_READ | COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    bool ok = b->fd >= 0 && build_levels(b, info, keys, records, order, entries);
    if (b->fd >= 0 && cob_os_close(b->fd) != 0)
        ok = false;
    if (!work)
        cob_os_free(b);
    return ok;
}

int cob_rdd_ntx_open(ntx *x, const char *name, bool writable)
{
    x->fd = cob_os_open(name, writable ? COB_OS_READ | COB_OS_WRITE : COB_OS_READ);
    if (x->fd < 0)
        return cob_os_exists(name) ? COB_RDD_DENIED : COB_RDD_ABSENT;
    unsigned char *h = x->cache[0].bytes;
    int64_t end = cob_os_seek(x->fd, 0, COB_OS_SEEK_END);
    if (end < 0 || !cob_rdd_read_at(x->fd, 0, h, NTX_PAGE) || !header_valid(h, end)) {
        cob_os_close(x->fd);
        x->fd = -1;
        return COB_RDD_INVALID;
    }
    x->writable = writable;
    set_shape(x, cob_get_le16(h + NTX_KEY_LENGTH));
    cob_copy(x->expression, h + NTX_KEY_TEXT, COB_RDD_KEY_MAX);
    x->expression[COB_RDD_KEY_MAX] = '\0';
    x->key_decimals = cob_get_le16(h + NTX_KEY_DECIMALS);
    x->unique = h[NTX_UNIQUE] != 0;
    x->descending = h[NTX_DESCENDING] != 0;
    x->signature = cob_get_le16(h);
    x->condition = x->signature == NTX_SIGNATURE_CONDITION;
    x->version = cob_get_le16(h + NTX_VERSION);
    x->generation = cob_get_le64(h + NTX_GENERATION);
    x->root = cob_get_le32(h + NTX_ROOT);
    x->free_list = cob_get_le32(h + NTX_FREE);
    x->end = (uint32_t)(end / NTX_PAGE * NTX_PAGE);
    x->header_dirty = false;
    x->changed = false;
    x->depth = 0;
    x->on = false;
    x->changes = 0;
    x->placed = 0;
    x->clock = 0;
    x->logging = false;
    for (uint32_t i = 0; i < COB_RDD_NTX_CACHE; i++) {
        x->cache[i].offset = 0;
        x->cache[i].pins = 0;
        x->cache[i].dirty = false;
    }
    return COB_RDD_OPENED;
}

/* The header's counters, root and free list, and the 64-bit counter of changes. */
static bool write_header(ntx *x)
{
    unsigned char h[NTX_COUNTS];
    unsigned char generation[8];
    cob_put_le16(h, (uint16_t)x->signature);
    cob_put_le16(h + NTX_VERSION, (uint16_t)x->version);
    cob_put_le32(h + NTX_ROOT, x->root);
    cob_put_le32(h + NTX_FREE, x->free_list);
    cob_put_le64(generation, x->generation);
    return cob_rdd_write_at(x->fd, NTX_GENERATION, generation, sizeof generation) && cob_rdd_write_at(x->fd, 0, h, sizeof h);
}

bool cob_rdd_ntx_flush(ntx *x)
{
    bool ok = true;
    for (uint32_t i = 0; i < COB_RDD_NTX_CACHE; i++) {
        page *p = &x->cache[i];
        if (p->offset && p->dirty) {
            if (!cob_rdd_write_at(x->fd, p->offset, p->bytes, NTX_PAGE))
                ok = false;
            else
                p->dirty = false;
        }
    }
    if (!ok)
        return false;
    if (!x->changed && !x->header_dirty)
        return true;
    if (x->changed) {
        x->version = (x->version + 1) & 0xFFFF;
        x->generation++;
    }
    if (!write_header(x))
        return false;
    x->changed = false;
    x->header_dirty = false;
    return true;
}

void cob_rdd_ntx_begin(ntx *x)
{
    x->logging = true;
    x->undoable = true;
    x->undo_count = 0;
    x->saved_root = x->root;
    x->saved_free_list = x->free_list;
    x->saved_end = x->end;
    x->saved_version = x->version;
    x->saved_generation = x->generation;
}

void cob_rdd_ntx_end(ntx *x)
{
    x->logging = false;
}

bool cob_rdd_ntx_rollback(ntx *x)
{
    if (!x->logging)
        return true;
    x->logging = false;
    x->changes++;
    x->on = false;
    x->depth = 0;
    if (!x->undoable)
        return false;
    bool ok = true;
    for (uint32_t i = 0; i < COB_RDD_NTX_CACHE; i++) {
        page *p = &x->cache[i];
        if (p->offset >= x->saved_end) {
            p->offset = 0;
            p->pins = 0;
            p->dirty = false;
        }
    }
    for (uint32_t i = 0; i < x->undo_count; i++) {
        const cob_rdd_ntx_undo *u = &x->undo[i];
        page *p = cache_find(x, u->offset);
        if (p) {
            cob_copy(p->bytes, u->bytes, NTX_PAGE);
            p->dirty = false;
        }
        if (!cob_rdd_write_at(x->fd, u->offset, u->bytes, NTX_PAGE))
            ok = false;
    }
    x->root = x->saved_root;
    x->free_list = x->saved_free_list;
    x->end = x->saved_end;
    x->version = x->saved_version;
    x->generation = x->saved_generation;
    x->changed = false;
    x->header_dirty = false;
    return write_header(x) && ok;
}

bool cob_rdd_ntx_close(ntx *x)
{
    if (x->fd < 0)
        return true;
    bool ok = !x->writable || cob_rdd_ntx_flush(x);
    if (cob_os_close(x->fd) != 0)
        ok = false;
    x->fd = -1;
    return ok;
}

/* The cursor on entry (path's last page, pos): its record number. */
static int on_entry(ntx *x, uint32_t *record)
{
    page *p = get(x, x->path[x->depth - 1].page);
    if (!p)
        return -1;
    *record = x->on_record = record_of(p->bytes, x->path[x->depth - 1].pos);
    release(p);
    x->on = true;
    x->placed = x->changes;
    return 1;
}

/* From the last level of the path, whose pos is at or past its count: up to the first ancestor with an entry at its
 * pos, which the cursor is then on (`back`: the one before its pos).  0 when there is none. */
static int climb(ntx *x, bool back, uint32_t *record)
{
    while (x->depth > 1) {
        x->depth--;
        page *p = get(x, x->path[x->depth - 1].page);
        if (!p)
            return -1;
        uint32_t n = count(p->bytes);
        uint32_t q = x->path[x->depth - 1].pos;
        release(p);
        if (back ? q > 0 : q < n) {
            if (back)
                x->path[x->depth - 1].pos = q - 1;
            return on_entry(x, record);
        }
    }
    x->on = false;
    return 0;
}

/* Down from page `offset` to a leaf along the first (`last`: the last) children, pushing the path. */
static bool edge(ntx *x, uint32_t offset, bool last)
{
    for (;;) {
        if (x->depth >= NTX_DEPTH)
            return false;
        page *p = get(x, offset);
        if (!p)
            return false;
        uint32_t n = count(p->bytes);
        uint32_t pos = last ? n : 0;
        x->path[x->depth].page = offset;
        x->path[x->depth].pos = pos;
        x->depth++;
        offset = child(p->bytes, pos);
        release(p);
        if (!offset) {
            if (last)
                x->path[x->depth - 1].pos = n ? n - 1 : 0;
            return true;
        }
    }
}

/* Places the cursor at the leaf the edge leads to: its first (last) entry, or past it when the leaf is empty. */
static int end_entry(ntx *x, bool last, uint32_t *record)
{
    page *p = get(x, x->path[x->depth - 1].page);
    if (!p)
        return -1;
    uint32_t n = count(p->bytes);
    release(p);
    if (n)
        return on_entry(x, record);
    if (!last)
        x->path[x->depth - 1].pos = 0;
    return climb(x, last, record);
}

int cob_rdd_ntx_first(ntx *x, uint32_t *record)
{
    x->depth = 0;
    return edge(x, x->root, false) ? end_entry(x, false, record) : -1;
}

int cob_rdd_ntx_last(ntx *x, uint32_t *record)
{
    x->depth = 0;
    return edge(x, x->root, true) ? end_entry(x, true, record) : -1;
}

int cob_rdd_ntx_next(ntx *x, uint32_t *record)
{
    page *p = get(x, x->path[x->depth - 1].page);
    if (!p)
        return -1;
    uint32_t pos = x->path[x->depth - 1].pos;
    uint32_t n = count(p->bytes);
    uint32_t right = child(p->bytes, pos + 1);
    release(p);
    x->path[x->depth - 1].pos = pos + 1;
    if (right)
        return edge(x, right, false) ? end_entry(x, false, record) : -1;
    return pos + 1 < n ? on_entry(x, record) : climb(x, false, record);
}

int cob_rdd_ntx_prev(ntx *x, uint32_t *record)
{
    page *p = get(x, x->path[x->depth - 1].page);
    if (!p)
        return -1;
    uint32_t pos = x->path[x->depth - 1].pos;
    uint32_t left = child(p->bytes, pos);
    release(p);
    if (left)
        return edge(x, left, true) ? end_entry(x, true, record) : -1;
    if (pos > 0) {
        x->path[x->depth - 1].pos = pos - 1;
        return on_entry(x, record);
    }
    return climb(x, true, record);
}

/* A place among the entries: before the first whose key's first `length` bytes come at or after `key` (`past`: after
 * them), or, with `whole`, before the entry (key, record). */
typedef struct bound {
    const unsigned char *key;
    uint32_t length;
    uint32_t record;
    bool whole;
    bool past;
} bound;

static bool before(const ntx *x, const bound *t, unsigned char *b, uint32_t i)
{
    if (t->whole)
        return compare_entry(x, t->key, t->record, b, i) > 0;
    int c = compare_keys(x, key_of(b, i), t->key, t->length);
    return t->past ? c <= 0 : c < 0;
}

/* The index in page `b` of its first entry not before the bound (its count when there is none). */
static uint32_t lower_bound(const ntx *x, const bound *t, unsigned char *b)
{
    uint32_t low = 0;
    uint32_t high = count(b);
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (before(x, t, b, middle))
            low = middle + 1;
        else
            high = middle;
    }
    return low;
}

/* Places the cursor on the first entry not before the bound; 0 when every entry is. */
static int descend(ntx *x, const bound *t, uint32_t *record)
{
    uint32_t offset = x->root;
    x->depth = 0;
    for (;;) {
        if (x->depth >= NTX_DEPTH)
            return -1;
        page *p = get(x, offset);
        if (!p)
            return -1;
        uint32_t low = lower_bound(x, t, p->bytes);
        x->path[x->depth].page = offset;
        x->path[x->depth].pos = low;
        x->depth++;
        uint32_t n = count(p->bytes);
        offset = child(p->bytes, low);
        release(p);
        if (!offset)
            return low < n ? on_entry(x, record) : climb(x, false, record);
    }
}

int cob_rdd_ntx_seek(ntx *x, const unsigned char *key, uint32_t length, bool past, bool backward, uint32_t *record)
{
    bound t = { key, length < x->key_length ? length : x->key_length, 0, false, past };
    int r = descend(x, &t, record);
    if (!backward)
        return r;
    if (r == 0)
        return cob_rdd_ntx_last(x, record);
    return r < 0 ? r : cob_rdd_ntx_prev(x, record);
}

/* The key of the entry the cursor is on, in the page cache until the next page is read; NULL when on none. */
static const unsigned char *current_key(ntx *x)
{
    if (!x->on)
        return NULL;
    page *p = get(x, x->path[x->depth - 1].page);
    if (!p)
        return NULL;
    const unsigned char *k = key_of(p->bytes, x->path[x->depth - 1].pos);
    release(p);
    return k;
}

bool cob_rdd_ntx_key(ntx *x, unsigned char *key)
{
    const unsigned char *k = current_key(x);
    if (k)
        cob_copy(key, k, x->key_length);
    return k != NULL;
}

bool cob_rdd_ntx_at(const ntx *x, uint32_t record)
{
    return x->on && x->placed == x->changes && x->on_record == record;
}

/* Equal keys come in the order they were added, which is record order for a file built by INDEX ON: the search by key
 * and record finds those; else the record's entry is looked for among the entries of its key. */
int cob_rdd_ntx_find(ntx *x, const unsigned char *key, uint32_t record)
{
    bound t = { key, x->key_length, record, true, false };
    uint32_t found;
    int r = descend(x, &t, &found);
    if (r < 0)
        return r;
    if (r > 0 && found == record) {
        const unsigned char *k = current_key(x);
        if (!k)
            return -1;
        if (cob_rdd_compare(k, key, x->key_length) == 0)
            return 1;
    }
    r = cob_rdd_ntx_seek(x, key, x->key_length, false, false, &found);
    while (r > 0) {
        const unsigned char *k = current_key(x);
        if (!k)
            return -1;
        if (cob_rdd_compare(k, key, x->key_length) != 0)
            return 0;
        if (found == record)
            return 1;
        r = cob_rdd_ntx_next(x, &found);
    }
    return r;
}

/* Whether the page at path level `d` is the last (`last`) or the first of its level: every page above it on the path
 * went down its last (first) child.  -1 after an error. */
static int at_edge(ntx *x, uint32_t d, bool last)
{
    for (uint32_t k = 0; k < d; k++) {
        if (!last) {
            if (x->path[k].pos != 0)
                return 0;
            continue;
        }
        page *p = get(x, x->path[k].page);
        if (!p)
            return -1;
        bool at_end = x->path[k].pos == count(p->bytes);
        release(p);
        if (!at_end)
            return 0;
    }
    return 1;
}

/* The page at path level `d` (`p`, pinned) overflows with the `total` entries in `all` (and the one after them): when
 * its left sibling has room, the first entry goes up to the parent and the parent's entry between them down to the
 * end of the sibling; else the same to the right with the last entry.  1 when done, 0 when no sibling has room, -1
 * after an error. */
static int shift_to_sibling(ntx *x, uint32_t d, page *p, unsigned char *all, uint32_t total)
{
    size_t es = x->entry_size;
    page *parent = get(x, x->path[d - 1].page);
    if (!parent)
        return -1;
    uint32_t ci = x->path[d - 1].pos;
    uint32_t pn = count(parent->bytes);
    for (int side = 0; side < 2; side++) {
        bool to_left = side == 0;
        if (to_left ? ci == 0 : ci >= pn)
            continue;
        uint32_t si = to_left ? ci - 1 : ci;
        page *s = get(x, child(parent->bytes, to_left ? ci - 1 : ci + 1));
        if (!s) {
            release(parent);
            return -1;
        }
        uint32_t sn = count(s->bytes);
        if (sn >= x->max) {
            release(s);
            continue;
        }
        unsigned char *between = entry(parent->bytes, si);
        unsigned char *sibling = x->scratch + (size_t)(total + 1) * es;
        load(x, s->bytes, sibling);
        if (to_left) {
            cob_copy(sibling + sn * es + NTX_CHILD, between + NTX_CHILD, es - NTX_CHILD);
            cob_put_le32(sibling + (sn + 1) * es, cob_get_le32(all));
            cob_fill(sibling + (sn + 1) * es + NTX_CHILD, 0, es - NTX_CHILD);
            cob_copy(between + NTX_CHILD, all + NTX_CHILD, es - NTX_CHILD);
            store(x, s->bytes, sibling, sn + 1);
            store(x, p->bytes, all + es, total - 1);
        } else {
            unsigned char *last = all + (size_t)(total - 1) * es;
            unsigned char *after = all + (size_t)total * es;
            cob_copy(sibling + es, sibling, (size_t)(sn + 1) * es);
            cob_put_le32(sibling, cob_get_le32(after));
            cob_copy(sibling + NTX_CHILD, between + NTX_CHILD, es - NTX_CHILD);
            cob_copy(between + NTX_CHILD, last + NTX_CHILD, es - NTX_CHILD);
            cob_put_le32(after, 0);
            cob_fill(last + NTX_CHILD, 0, es - NTX_CHILD);
            store(x, s->bytes, sibling, sn + 1);
            store(x, p->bytes, all, total - 1);
        }
        touched(x, s);
        touched(x, p);
        touched(x, parent);
        release(s);
        release(parent);
        return 1;
    }
    release(parent);
    return 0;
}

/* Inserts entry `e` (its page offset set) at `pos` of the page at path level `d`, and `right` as the page after it
 * (in a branch: the right half of the page it was split from).  Splits up the path as needed. */
static bool insert_at(ntx *x, uint32_t d, uint32_t pos, unsigned char *e, uint32_t right)
{
    page *p = get(x, x->path[d].page);
    if (!p)
        return false;
    uint32_t n = count(p->bytes);
    size_t es = x->entry_size;
    if (n < x->max) {
        unsigned char *b = p->bytes;
        uint16_t free_slot = cob_get_le16(b + slot_of(n + 1));
        cob_copy(b + slot_of(pos + 1), b + slot_of(pos), NTX_SLOT * (size_t)(n + 1 - pos));
        cob_put_le16(b + slot_of(pos), free_slot);
        cob_copy(b + free_slot, e, es);
        if (right)
            cob_put_le32(entry(b, pos + 1), right);
        cob_put_le16(b, (uint16_t)(n + 1));
        touched(x, p);
        release(p);
        return true;
    }
    /* The max + 1 entries and the one after them; `e` may be the entry a split below sent up, past them. */
    unsigned char *all = x->scratch;
    load(x, p->bytes, all);
    cob_copy(all + (pos + 1) * es, all + pos * es, (size_t)(n + 1 - pos) * es);
    cob_copy(all + pos * es, e, es);
    if (right)
        cob_put_le32(all + (pos + 1) * es, right);
    /* Where the page splits: halves; but at the end of the last page of its level (keys added in order) the left
     * page keeps all it can, at the start of the first one the right page does, so that pages filled in order stay
     * full. */
    int at_end = pos == n || pos == 0 ? at_edge(x, d, pos == n) : 0;
    if (at_end < 0) {
        release(p);
        return false;
    }
    uint32_t total = n + 1;
    uint32_t left = !at_end ? x->half : pos == n ? total - 2 : 1;
    if (!at_end && d > 0) {
        int moved = shift_to_sibling(x, d, p, all, total);
        if (moved != 0) {
            release(p);
            return moved > 0;
        }
    }
    page *r = new_page(x);
    if (!r) {
        release(p);
        return false;
    }
    unsigned char *middle = all + (size_t)(2 * x->max + 2) * es;
    cob_copy(middle, all + left * es, es);
    store(x, r->bytes, all + (left + 1) * es, total - left - 1);
    cob_fill(all + left * es + NTX_CHILD, 0, es - NTX_CHILD);
    store(x, p->bytes, all, left);
    touched(x, p);
    cob_put_le32(middle, p->offset);
    uint32_t right_offset = r->offset;
    release(r);
    release(p);
    if (d > 0)
        return insert_at(x, d - 1, x->path[d - 1].pos, middle, right_offset);
    page *root = new_page(x);
    if (!root)
        return false;
    cob_copy(all, middle, es);
    cob_fill(all + es, 0, es);
    cob_put_le32(all + es, right_offset);
    store(x, root->bytes, all, 1);
    x->root = root->offset;
    x->header_dirty = true;
    release(root);
    return true;
}

bool cob_rdd_ntx_insert(ntx *x, const unsigned char *key, uint32_t record)
{
    uint32_t found;
    if (x->unique) {
        int r = cob_rdd_ntx_seek(x, key, x->key_length, false, false, &found);
        if (r < 0)
            return false;
        if (r > 0) {
            const unsigned char *k = current_key(x);
            if (!k)
                return false;
            if (cob_rdd_compare(k, key, x->key_length) == 0)
                return true;
        }
    }
    bound t = { key, x->key_length, record, false, true };
    if (descend(x, &t, &found) < 0)
        return false;
    /* The descent went down to a leaf; climbing back (on an ancestor's entry) left the path shorter: go down again
     * along the child before that entry to the leaf where the new one goes, at its end. */
    page *p = get(x, x->path[x->depth - 1].page);
    if (!p)
        return false;
    uint32_t c = child(p->bytes, x->path[x->depth - 1].pos);
    release(p);
    if (c && !edge(x, c, true))
        return false;
    uint32_t pos = x->path[x->depth - 1].pos;
    if (c) {
        p = get(x, x->path[x->depth - 1].page);
        if (!p)
            return false;
        pos = count(p->bytes);
        release(p);
    }
    unsigned char e[COB_RDD_KEY_MAX + NTX_ENTRY_HEAD];
    cob_fill(e, 0, NTX_ENTRY_HEAD);
    cob_put_le32(e + NTX_CHILD, record);
    cob_copy(e + NTX_ENTRY_HEAD, key, x->key_length);
    x->changes++;
    x->on = false;
    return insert_at(x, x->depth - 1, pos, e, 0);
}

/* Removes entry `pos` of a page (its page offset goes with it; the next entry keeps its own). */
static void remove_entry(ntx *x, page *p, uint32_t pos)
{
    unsigned char *b = p->bytes;
    uint32_t n = count(b);
    uint16_t freed = cob_get_le16(b + slot_of(pos));
    cob_copy(b + slot_of(pos), b + slot_of(pos + 1), NTX_SLOT * (size_t)(n - pos));
    cob_put_le16(b + slot_of(n), freed);
    cob_put_le16(b, (uint16_t)(n - 1));
    touched(x, p);
}

/* After a removal at path level d: a page under half takes an entry from a sibling with more than half, or joins it
 * with the entry between them; up the path as the parent loses one. */
static bool rebalance_up(ntx *x, uint32_t d)
{
    size_t es = x->entry_size;
    for (; d > 0; d--) {
        page *p = get(x, x->path[d].page);
        if (!p)
            return false;
        if (count(p->bytes) >= x->half) {
            release(p);
            return true;
        }
        page *parent = get(x, x->path[d - 1].page);
        if (!parent) {
            release(p);
            return false;
        }
        uint32_t ci = x->path[d - 1].pos;
        uint32_t pn = count(parent->bytes);
        bool use_left = ci > 0;
        uint32_t si = use_left ? ci - 1 : ci;
        page *s = ci > pn || (!use_left && ci + 1 > pn) ? NULL : get(x, child(parent->bytes, use_left ? ci - 1 : ci + 1));
        if (!s) {
            release(parent);
            release(p);
            return false;
        }
        page *lp = use_left ? s : p;
        page *rp = use_left ? p : s;
        unsigned char *all = x->scratch;
        uint32_t ln = load(x, lp->bytes, all);
        cob_copy(all + ln * es + NTX_CHILD, entry(parent->bytes, si) + NTX_CHILD, es - NTX_CHILD);
        uint32_t rn = load(x, rp->bytes, all + (ln + 1) * es);
        uint32_t total = ln + 1 + rn;
        if ((use_left ? ln : rn) > x->half) {
            uint32_t left = total / 2;
            store(x, lp->bytes, all, left);
            cob_copy(entry(parent->bytes, si) + NTX_CHILD, all + left * es + NTX_CHILD, es - NTX_CHILD);
            store(x, rp->bytes, all + (left + 1) * es, total - left - 1);
            touched(x, lp);
            touched(x, rp);
            touched(x, parent);
            release(s);
            release(parent);
            release(p);
            return true;
        }
        store(x, lp->bytes, all, total);
        touched(x, lp);
        uint32_t left_offset = lp->offset;
        free_page(x, rp);
        cob_put_le32(entry(parent->bytes, si + 1), left_offset);
        remove_entry(x, parent, si);
        bool empty_root = d - 1 == 0 && count(parent->bytes) == 0;
        if (empty_root) {
            x->root = left_offset;
            x->header_dirty = true;
            free_page(x, parent);
        }
        release(s);
        release(parent);
        release(p);
        if (empty_root)
            return true;
    }
    return true;
}

bool cob_rdd_ntx_delete(ntx *x, const unsigned char *key, uint32_t record)
{
    int r = cob_rdd_ntx_find(x, key, record);
    if (r <= 0)
        return r == 0;
    x->changes++;
    x->on = false;
    uint32_t d = x->depth - 1;
    uint32_t pos = x->path[d].pos;
    page *p = get(x, x->path[d].page);
    if (!p)
        return false;
    uint32_t c = child(p->bytes, pos);
    if (c) {
        /* A branch entry: the one before it, last in a leaf, takes its place. */
        release(p);
        if (!edge(x, c, true))
            return false;
        page *leaf = get(x, x->path[x->depth - 1].page);
        if (!leaf)
            return false;
        p = get(x, x->path[d].page);
        if (!p) {
            release(leaf);
            return false;
        }
        uint32_t last = count(leaf->bytes) - 1;
        cob_copy(entry(p->bytes, pos) + NTX_CHILD, entry(leaf->bytes, last) + NTX_CHILD, x->entry_size - NTX_CHILD);
        touched(x, p);
        release(p);
        remove_entry(x, leaf, last);
        release(leaf);
        return rebalance_up(x, x->depth - 1);
    }
    remove_entry(x, p, pos);
    release(p);
    return rebalance_up(x, d);
}

typedef struct check_state {
    uint64_t entries;
    uint32_t leaf_depth;
    uint32_t visits;
    bool has_last;
    unsigned char last[COB_RDD_KEY_MAX];
} check_state;

/* Checks the subtree of page `offset` at `depth`: an entry or more (the root: a leaf may be empty), its leaves at the
 * depth of the first leaf, every key not before the one seen before it.  Pages are not always half full: splits of
 * keys added in order leave the first or last page of a level short, and a short page that takes entries from its
 * sibling shares them evenly, both halves short when it was nearly empty, as the reference's do. */
static bool check_page(ntx *x, uint32_t offset, uint32_t depth, check_state *s)
{
    if (depth >= NTX_DEPTH || s->visits == 0)
        return false;
    s->visits--;
    page *p = get(x, offset);
    if (!p)
        return false;
    uint32_t n = count(p->bytes);
    bool leaf = child(p->bytes, 0) == 0;
    bool ok = n > 0 || (leaf && offset == x->root);
    uint32_t children[COB_RDD_NTX_PAGE / NTX_ENTRY_HEAD + 1];
    for (uint32_t i = 0; i <= n; i++) {
        children[i] = child(p->bytes, i);
        if ((children[i] == 0) != leaf)
            ok = false;
    }
    release(p);
    if (leaf && s->leaf_depth == 0)
        s->leaf_depth = depth + 1;
    else if (leaf && s->leaf_depth != depth + 1)
        ok = false;
    for (uint32_t i = 0; ok && i <= n; i++) {
        if (!leaf && !check_page(x, children[i], depth + 1, s))
            return false;
        if (i == n)
            break;
        p = get(x, offset);
        if (!p)
            return false;
        const unsigned char *k = key_of(p->bytes, i);
        if (s->has_last && compare_keys(x, s->last, k, x->key_length) > 0)
            ok = false;
        cob_copy(s->last, k, x->key_length);
        release(p);
        s->has_last = true;
        s->entries++;
    }
    return ok;
}

bool cob_rdd_ntx_check(ntx *x, uint64_t *entries)
{
    check_state s;
    s.entries = 0;
    s.leaf_depth = 0;
    s.visits = x->end / NTX_PAGE + 1;
    s.has_last = false;
    bool ok = check_page(x, x->root, 0, &s);
    uint32_t pages = 0;
    for (uint32_t offset = x->free_list; ok && offset; pages++) {
        page *p = get_page(x, offset, true);
        if (!p || count(p->bytes) != 0 || pages > x->end / NTX_PAGE)
            ok = false;
        if (!p)
            break;
        offset = child(p->bytes, 0);
        release(p);
    }
    *entries = s.entries;
    return ok;
}
