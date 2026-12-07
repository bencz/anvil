/* The key index of an indexed file, kept in memory while the file is open
 * and stored when it closes.  File layout, little-endian: the magic "CBYX",
 * a 16-bit version, the 16-bit key length, the 32-bit entry count and four
 * reserved bytes, then the entries in ascending key order, each the key
 * bytes followed by the 32-bit record number (from 0). */
#include "cob_internal.h"

static const unsigned char index_magic[4] = { 'C', 'B', 'Y', 'X' };
enum { INDEX_VERSION = 1, INDEX_RECORD_SIZE = 4 };

static size_t entry_size(const cob_index *index)
{
    return (size_t)index->key_length + INDEX_RECORD_SIZE;
}

static int compare_key(const unsigned char *a, const unsigned char *b, int32_t length)
{
    for (int32_t i = 0; i < length; i++)
        if (a[i] != b[i])
            return a[i] < b[i] ? -1 : 1;
    return 0;
}

/* The position of the first entry not below `key`; *found when equal. */
static uint32_t lower_bound(const cob_index *index, const unsigned char *key, bool *found)
{
    uint32_t low = 0;
    uint32_t high = index->count;
    while (low < high) {
        uint32_t middle = low + (high - low) / 2;
        if (compare_key(index->entries + middle * entry_size(index), key, index->key_length) < 0)
            low = middle + 1;
        else
            high = middle;
    }
    *found = low < index->count && compare_key(index->entries + low * entry_size(index), key, index->key_length) == 0;
    return low;
}

void cob_index_create(cob_index *index, const char *name)
{
    index->name = name;
    index->key_length = 0;
    index->count = 0;
    index->capacity = 0;
    index->entries = NULL;
    index->changed = true;
}

size_t cob_index_encode(const cob_index *index, unsigned char *out)
{
    size_t size = COB_INDEX_HEADER_SIZE + (size_t)index->count * entry_size(index);
    if (!out)
        return size;
    cob_fill(out, 0, COB_INDEX_HEADER_SIZE);
    cob_copy(out, index_magic, sizeof index_magic);
    cob_put_le16(out + 4, INDEX_VERSION);
    cob_put_le16(out + 6, (uint16_t)index->key_length);
    cob_put_le32(out + 8, index->count);
    cob_copy(out + COB_INDEX_HEADER_SIZE, index->entries, (size_t)index->count * entry_size(index));
    return size;
}

bool cob_index_decode(cob_index *index, const unsigned char *image, size_t size)
{
    if (size < COB_INDEX_HEADER_SIZE || compare_key(image, index_magic, sizeof index_magic) != 0 ||
        cob_get_le16(image + 4) != INDEX_VERSION)
        return false;
    index->key_length = cob_get_le16(image + 6);
    index->count = cob_get_le32(image + 8);
    size_t entries = (size_t)index->count * entry_size(index);
    if ((index->key_length == 0 && index->count != 0) || size - COB_INDEX_HEADER_SIZE != entries)
        return false;
    index->capacity = index->count;
    index->entries = index->count ? cob_alloc(entries) : NULL;
    cob_copy(index->entries, image + COB_INDEX_HEADER_SIZE, entries);
    index->changed = false;
    return true;
}

bool cob_index_load(cob_index *index, const char *name)
{
    cob_index_create(index, name);
    int fd = cob_os_open(name, COB_OS_READ);
    if (fd < 0)
        return false;
    int64_t size = cob_os_seek(fd, 0, COB_OS_SEEK_END);
    bool ok = size >= 0 && cob_os_seek(fd, 0, COB_OS_SEEK_SET) == 0;
    unsigned char *image = ok ? cob_alloc((size_t)size) : NULL;
    ok = ok && cob_os_read(fd, image, (size_t)size) == size && cob_index_decode(index, image, (size_t)size);
    cob_os_free(image);
    cob_os_close(fd);
    return ok;
}

int64_t cob_index_lookup(const cob_index *index, const unsigned char *key, int32_t key_length)
{
    if (key_length != index->key_length)
        return -1;
    bool found;
    uint32_t position = lower_bound(index, key, &found);
    return found ? (int64_t)cob_get_le32(index->entries + position * entry_size(index) + index->key_length) : -1;
}

bool cob_index_insert(cob_index *index, const unsigned char *key, int32_t key_length, uint32_t record)
{
    if (index->key_length == 0 && index->count == 0)
        index->key_length = key_length;
    if (key_length != index->key_length)
        cob_runtime_error_name("key length does not match the index '", index->name, "'");
    bool found;
    uint32_t position = lower_bound(index, key, &found);
    if (found)
        return false;
    size_t size = entry_size(index);
    if (index->count == index->capacity) {
        uint32_t capacity = index->capacity ? index->capacity * 2 : 16;
        unsigned char *entries = cob_alloc((size_t)capacity * size);
        cob_copy(entries, index->entries, (size_t)index->count * size);
        cob_os_free(index->entries);
        index->entries = entries;
        index->capacity = capacity;
    }
    unsigned char *slot = index->entries + position * size;
    cob_copy(slot + size, slot, (size_t)(index->count - position) * size);
    cob_copy(slot, key, (size_t)key_length);
    cob_put_le32(slot + key_length, record);
    index->count++;
    index->changed = true;
    return true;
}

bool cob_index_save(cob_index *index)
{
    if (!index->changed)
        return true;
    size_t size = cob_index_encode(index, NULL);
    unsigned char *image = cob_alloc(size);
    cob_index_encode(index, image);
    int fd = cob_os_open(index->name, COB_OS_WRITE | COB_OS_CREATE | COB_OS_TRUNCATE);
    bool ok = fd >= 0 && cob_os_write(fd, image, size) == (int64_t)size;
    if (fd >= 0)
        cob_os_close(fd);
    cob_os_free(image);
    index->changed = !ok;
    return ok;
}

void cob_index_free(cob_index *index)
{
    cob_os_free(index->entries);
    index->entries = NULL;
    index->count = 0;
    index->capacity = 0;
}
