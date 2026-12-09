/* SORT and MERGE.  Released records collect in a memory chunk; a full chunk
 * is sorted and written as a run to a temporary file.  Returning sorts the
 * last chunk and, when runs were written, merges them (MERGE_WAY at a time,
 * in passes through a second temporary file until MERGE_WAY runs or fewer
 * remain).  Equal keys keep the order the records came in: the chunk sort is
 * a stable merge sort, and a merge prefers the earlier run on a tie.  A
 * MERGE is the same: its inputs, given in order, sort stably. */
#include "io.h"

enum { MERGE_WAY = 16, DEFAULT_CHUNK = 1 << 20, SORT_KEYS_MAX = 64 };

typedef struct sort_key {
    int32_t offset;
    int32_t size;
    const cob_attr *attr;
    bool descending;
    bool numeric;
} sort_key;

typedef struct sort_run {
    int64_t offset;
    uint32_t count;
} sort_run;

typedef struct run_cursor {
    int fd;
    int64_t offset;
    uint32_t remaining;
    unsigned char *buffer;
    uint32_t capacity;
    uint32_t filled;
    uint32_t next;
} run_cursor;

struct cob_sort {
    const cob_file_desc *desc;
    int32_t size;
    int32_t key_count;
    sort_key keys[SORT_KEYS_MAX];
    unsigned char *chunk;
    uint32_t *order;
    uint32_t *scratch;
    uint32_t capacity;
    uint32_t count;
    bool returning;
    uint32_t served;
    char spool_name[2][COB_TEMPORARY_NAME_MAX];
    int spool_fd[2];
    int current_spool;
    sort_run *runs;
    uint32_t run_count;
    size_t run_capacity;
    run_cursor cursors[MERGE_WAY];
    uint32_t cursor_count;
};

static size_t chunk_bytes = DEFAULT_CHUNK;
static cob_file *free_slots;
/* The sorts open (linked by next_open, which a sort file uses for nothing else). */
static cob_file *open_sorts;
static unsigned temporary_counter;
/* Names tried for a temporary file before giving up (each another process's). */
enum { TEMPORARY_ATTEMPTS = 1 << 16 };

void cob_sort_set_chunk_size(size_t bytes)
{
    chunk_bytes = bytes;
}

int cob_temporary_create(char *out)
{
    static const char prefix[] = COB_TEMPORARY_PREFIX;
    for (int attempt = 0; attempt < TEMPORARY_ATTEMPTS; attempt++) {
        size_t length = sizeof prefix - 1;
        cob_copy(out, prefix, length);
        length += cob_integer_text(temporary_counter++, out + length);
        cob_copy(out + length, ".tmp", 5);
        int fd = cob_os_open(out, COB_OS_READ | COB_OS_WRITE | COB_OS_CREATE | COB_OS_EXCLUSIVE);
        if (fd >= 0 || !cob_os_exists(out))
            return fd;
    }
    return -1;
}

static int compare_records(const cob_sort *sort, const unsigned char *a, const unsigned char *b)
{
    for (int32_t i = 0; i < sort->key_count; i++) {
        const sort_key *key = &sort->keys[i];
        int order;
        if (key->numeric) {
            cob_field left = { (unsigned char *)a + key->offset, key->attr, key->size };
            cob_field right = { (unsigned char *)b + key->offset, key->attr, key->size };
            order = cob_compare(&left, &right);
        } else
            order = cob_memcmp(a + key->offset, b + key->offset, (size_t)key->size);
        if (order)
            return key->descending ? -order : order;
    }
    return 0;
}

static const unsigned char *chunk_record(const cob_sort *sort, uint32_t index)
{
    return sort->chunk + (size_t)index * (size_t)sort->size;
}

static int compare_chunk_records(const void *context, uint32_t a, uint32_t b)
{
    const cob_sort *sort = context;
    return compare_records(sort, chunk_record(sort, a), chunk_record(sort, b));
}

/* The chunk's record numbers in the order of their keys, equal keys in the order released. */
static void sort_chunk(cob_sort *sort)
{
    for (uint32_t i = 0; i < sort->count; i++)
        sort->order[i] = i;
    cob_merge_sort(sort->order, sort->scratch, sort->count, compare_chunk_records, sort);
}

static int open_spool(cob_sort *sort, int which)
{
    if (sort->spool_fd[which] < 0) {
        sort->spool_fd[which] = cob_temporary_create(sort->spool_name[which]);
        if (sort->spool_fd[which] < 0)
            cob_runtime_error_name("could not create the sort file '", sort->spool_name[which], "'");
    }
    return sort->spool_fd[which];
}

static void add_run(cob_sort *sort, int64_t offset, uint32_t count)
{
    void *runs = sort->runs;
    if (!cob_reserve(&runs, &sort->run_capacity, (size_t)sort->run_count + 1, sizeof *sort->runs, (size_t)sort->run_count * sizeof *sort->runs))
        cob_runtime_error("no memory for the sort's runs");
    sort->runs = runs;
    sort->runs[sort->run_count].offset = offset;
    sort->runs[sort->run_count].count = count;
    sort->run_count++;
}

static void write_all(int fd, const void *data, size_t size)
{
    if (cob_os_write(fd, data, size) != (int64_t)size)
        cob_runtime_error("could not write the sort file");
}

static void spill_chunk(cob_sort *sort)
{
    if (sort->count == 0)
        return;
    sort_chunk(sort);
    int fd = open_spool(sort, sort->current_spool);
    int64_t offset = cob_os_seek(fd, 0, COB_OS_SEEK_END);
    for (uint32_t i = 0; i < sort->count; i++)
        write_all(fd, chunk_record(sort, sort->order[i]), (size_t)sort->size);
    add_run(sort, offset, sort->count);
    sort->count = 0;
}

static void cursor_fill(cob_sort *sort, run_cursor *cursor)
{
    uint32_t records = cursor->remaining < cursor->capacity ? cursor->remaining : cursor->capacity;
    size_t bytes = (size_t)records * (size_t)sort->size;
    if (cob_os_seek(cursor->fd, cursor->offset, COB_OS_SEEK_SET) != cursor->offset || cob_os_read(cursor->fd, cursor->buffer, bytes) != (int64_t)bytes)
        cob_runtime_error("could not read the sort file");
    cursor->offset += (int64_t)bytes;
    cursor->remaining -= records;
    cursor->filled = records;
    cursor->next = 0;
}

/* The record a cursor holds next, or NULL when its run is exhausted. */
static const unsigned char *cursor_record(cob_sort *sort, run_cursor *cursor)
{
    if (cursor->next == cursor->filled) {
        if (cursor->remaining == 0)
            return NULL;
        cursor_fill(sort, cursor);
    }
    return cursor->buffer + (size_t)cursor->next * (size_t)sort->size;
}

/* Cursors over runs [first, first + count) of `runs` in the current spool,
 * sharing the chunk memory; the share after the last is free for an output
 * buffer. */
static uint32_t open_cursors(cob_sort *sort, const sort_run *runs, uint32_t first, uint32_t count)
{
    uint32_t share = sort->capacity / (count + 1);
    if (share == 0)
        share = 1;
    int fd = sort->spool_fd[sort->current_spool];
    for (uint32_t i = 0; i < count; i++) {
        run_cursor *cursor = &sort->cursors[i];
        cursor->fd = fd;
        cursor->offset = runs[first + i].offset;
        cursor->remaining = runs[first + i].count;
        cursor->buffer = sort->chunk + (size_t)i * share * (size_t)sort->size;
        cursor->capacity = share;
        cursor->filled = 0;
        cursor->next = 0;
    }
    sort->cursor_count = count;
    return share;
}

/* The cursor whose record comes first (the earliest run on a tie), or -1. */
static int smallest(cob_sort *sort)
{
    int best = -1;
    const unsigned char *best_record = NULL;
    for (uint32_t i = 0; i < sort->cursor_count; i++) {
        const unsigned char *record = cursor_record(sort, &sort->cursors[i]);
        if (record && (!best_record || compare_records(sort, record, best_record) < 0)) {
            best = (int)i;
            best_record = record;
        }
    }
    return best;
}

/* Merges groups of MERGE_WAY runs into the other spool until few enough
 * runs remain for the final merge. */
static void merge_passes(cob_sort *sort)
{
    while (sort->run_count > MERGE_WAY) {
        int target = 1 - sort->current_spool;
        int out = open_spool(sort, target);
        if (cob_os_seek(out, 0, COB_OS_SEEK_SET) != 0)
            cob_runtime_error("could not write the sort file");
        sort_run *runs = sort->runs;
        uint32_t run_count = sort->run_count;
        sort->runs = NULL;
        sort->run_count = 0;
        sort->run_capacity = 0;
        int64_t offset = 0;
        for (uint32_t first = 0; first < run_count; first += MERGE_WAY) {
            uint32_t count = run_count - first < MERGE_WAY ? run_count - first : MERGE_WAY;
            uint32_t share = open_cursors(sort, runs, first, count);
            unsigned char *output = sort->chunk + (size_t)count * share * (size_t)sort->size;
            uint32_t buffered = 0;
            uint32_t total = 0;
            for (int i = smallest(sort); i >= 0; i = smallest(sort)) {
                run_cursor *cursor = &sort->cursors[i];
                cob_copy(output + (size_t)buffered * (size_t)sort->size, cursor_record(sort, cursor), (size_t)sort->size);
                cursor->next++;
                total++;
                if (++buffered == share) {
                    write_all(out, output, (size_t)buffered * (size_t)sort->size);
                    buffered = 0;
                }
            }
            write_all(out, output, (size_t)buffered * (size_t)sort->size);
            add_run(sort, offset, total);
            offset += (int64_t)total * sort->size;
        }
        cob_free(runs);
        sort->current_spool = target;
    }
}

static void begin_returning(cob_sort *sort)
{
    sort->returning = true;
    sort->served = 0;
    if (sort->run_count == 0) {
        sort_chunk(sort);
        return;
    }
    spill_chunk(sort);
    merge_passes(sort);
    open_cursors(sort, sort->runs, 0, sort->run_count);
}

/* The next record in order into the sort file's record area; false at the end. */
static bool next_record(cob_sort *sort)
{
    if (!sort->returning)
        begin_returning(sort);
    unsigned char *area = sort->desc->record->data;
    if (sort->run_count == 0) {
        if (sort->served == sort->count)
            return false;
        cob_copy(area, chunk_record(sort, sort->order[sort->served++]), (size_t)sort->size);
        return true;
    }
    int i = smallest(sort);
    if (i < 0)
        return false;
    cob_copy(area, cursor_record(sort, &sort->cursors[i]), (size_t)sort->size);
    sort->cursors[i].next++;
    return true;
}

static cob_sort *sort_of(cob_file **slot)
{
    if (!*slot || (*slot)->kind != COB_KIND_SORT)
        cob_runtime_error("SORT file is not open");
    return (*slot)->sort;
}

int32_t cob_sort_init(cob_file **slot, const cob_file_desc *desc, int32_t key_count, cob_field **keys, const int32_t *descending)
{
    if (*slot)
        cob_sort_close(slot);
    if (key_count > SORT_KEYS_MAX)
        cob_runtime_error("too many SORT keys");
    cob_file *file = free_slots;
    if (file)
        free_slots = file->next_open;
    else {
        file = cob_alloc(sizeof *file);
        file->sort = cob_alloc(sizeof *file->sort);
    }
    cob_sort *sort = file->sort;
    cob_fill(sort, 0, sizeof *sort);
    file->kind = COB_KIND_SORT;
    file->desc = desc;
    sort->desc = desc;
    sort->size = desc->record->size > 0 ? desc->record->size : 1;
    sort->key_count = key_count;
    for (int32_t i = 0; i < key_count; i++) {
        sort->keys[i].offset = (int32_t)(keys[i]->data - desc->record->data);
        sort->keys[i].size = keys[i]->size;
        sort->keys[i].attr = keys[i]->attr;
        sort->keys[i].descending = descending[i] != 0;
        sort->keys[i].numeric = cob_type_is_numeric(keys[i]->attr->type);
    }
    size_t per_record = (size_t)sort->size + 2 * sizeof(uint32_t);
    size_t capacity = chunk_bytes / per_record;
    if (capacity < MERGE_WAY + 1)
        capacity = MERGE_WAY + 1;
    /* The sort's own block for its chunk and its two index arrays (order first): a SORT of a program called from an
     * OUTPUT PROCEDURE has its own too. */
    unsigned char *memory = cob_alloc(capacity * per_record + sizeof(uint32_t));
    sort->capacity = (uint32_t)capacity;
    sort->order = (uint32_t *)(void *)memory;
    sort->scratch = sort->order + capacity;
    sort->chunk = memory + 2 * capacity * sizeof(uint32_t);
    sort->spool_fd[0] = -1;
    sort->spool_fd[1] = -1;
    file->next_open = open_sorts;
    open_sorts = file;
    *slot = file;
    return 0;
}

int32_t cob_sort_release(cob_file **slot)
{
    cob_sort *sort = sort_of(slot);
    if (sort->returning)
        cob_runtime_error("RELEASE after the sort has started returning records");
    if (sort->count == sort->capacity)
        spill_chunk(sort);
    cob_copy(sort->chunk + (size_t)sort->count * (size_t)sort->size, sort->desc->record->data, (size_t)sort->size);
    sort->count++;
    return 0;
}

int32_t cob_sort_return(cob_file **slot, int32_t handled)
{
    cob_sort *sort = sort_of(slot);
    if (next_record(sort))
        return 0;
    if (!(handled & (COB_HANDLES_AT_END | COB_HANDLES_ERROR)))
        cob_runtime_error("RETURN after the last sorted record");
    return COB_STATUS_AT_END;
}

/* Copies between record areas of different sizes: the rest padded with spaces. */
static void copy_record(unsigned char *target, int32_t target_size, const unsigned char *source, int32_t source_size)
{
    int32_t count = source_size < target_size ? source_size : target_size;
    cob_copy(target, source, (size_t)count);
    cob_fill(target + count, ' ', (size_t)(target_size - count));
}

int32_t cob_sort_using(cob_file **slot, cob_file **file, const cob_file_desc *file_desc)
{
    cob_sort *sort = sort_of(slot);
    int32_t status = cob_open(file, file_desc, COB_OPEN_INPUT, 0);
    if (status >= COB_STATUS_AT_END)
        return status;
    while ((status = cob_read(file, file_desc, COB_READ_NEXT, 0, COB_HANDLES_AT_END)) < COB_STATUS_AT_END) {
        copy_record(sort->desc->record->data, sort->size, file_desc->record->data, cob_file_record_size(*file));
        cob_sort_release(slot);
    }
    cob_close(file, file_desc, COB_CLOSE_NORMAL, 0);
    return status == COB_STATUS_AT_END ? COB_STATUS_OK : status;
}

int32_t cob_sort_giving(cob_file **slot, int32_t count, cob_file **const *files, const cob_file_desc *const *descs)
{
    cob_sort *sort = sort_of(slot);
    int32_t status = COB_STATUS_OK;
    int32_t opened = 0;
    while (opened < count && status < COB_STATUS_AT_END) {
        status = cob_open(files[opened], descs[opened], COB_OPEN_OUTPUT, 0);
        if (status < COB_STATUS_AT_END)
            opened++;
    }
    while (status < COB_STATUS_AT_END && next_record(sort)) {
        for (int32_t i = 0; i < opened && status < COB_STATUS_AT_END; i++) {
            int32_t size = descs[i]->record->size;
            copy_record(descs[i]->record->data, size, sort->desc->record->data, sort->size);
            status = cob_write(files[i], descs[i], size, COB_ADVANCE_NONE, 0, 0);
        }
    }
    for (int32_t i = 0; i < opened; i++)
        cob_close(files[i], descs[i], COB_CLOSE_NORMAL, 0);
    return status < COB_STATUS_AT_END ? COB_STATUS_OK : status;
}

void cob_sort_finish(void)
{
    while (open_sorts) {
        cob_file *file = open_sorts;
        cob_sort_close(&file);
    }
}

void cob_sort_close(cob_file **slot)
{
    cob_file *file = *slot;
    if (!file || file->kind != COB_KIND_SORT)
        return;
    cob_sort *sort = file->sort;
    for (cob_file **link = &open_sorts; *link; link = &(*link)->next_open) {
        if (*link == file) {
            *link = file->next_open;
            break;
        }
    }
    for (int i = 0; i < 2; i++) {
        if (sort->spool_fd[i] >= 0) {
            cob_os_close(sort->spool_fd[i]);
            cob_os_remove(sort->spool_name[i]);
        }
    }
    cob_free(sort->runs);
    cob_free(sort->order);
    sort->order = NULL;
    file->next_open = free_slots;
    free_slots = file;
    *slot = NULL;
}
