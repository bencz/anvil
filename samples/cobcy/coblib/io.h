/* Declarations shared by the I/O sources of coblib (file.c, sort.c). */
#ifndef COB_IO_H
#define COB_IO_H

#include "cob_internal.h"
#include "cob_rdd.h"


/* A buffered file descriptor used for reading or writing (switching
 * direction flushes or drops the buffer); `position` is the logical offset
 * of the next byte.  `error` is the FILE STATUS of a write or read that
 * failed (COB_STATUS_FULL when the device had no room, else
 * COB_STATUS_PERMANENT; the bytes a write held are dropped, a read ends
 * there), 0 when none did. */
typedef struct cob_stream {
    int fd;
    bool writing;
    bool eof;
    int32_t error;
    uint32_t start;
    uint32_t end;
    int64_t position;
    unsigned char buffer[COB_STREAM_BUFFER];
} cob_stream;

void cob_stream_init(cob_stream *s, int fd, bool writing);
void cob_stream_flush(cob_stream *s);
/* The status of a write or read that failed since the last call (0 for none). */
int32_t cob_stream_error(cob_stream *s);
void cob_stream_put(cob_stream *s, const void *data, size_t size);
/* The next byte, or -1 at the end of the file. */
int cob_stream_peek(cob_stream *s);
int cob_stream_get(cob_stream *s);
/* Reads up to `size` bytes; returns how many. */
size_t cob_stream_read(cob_stream *s, void *data, size_t size);
/* Moves to an absolute offset (the buffer flushed or dropped). */
bool cob_stream_seek(cob_stream *s, int64_t offset);

typedef enum cob_file_kind {
    COB_KIND_CONSOLE,
    COB_KIND_RECORD,
    COB_KIND_LINE,
    COB_KIND_KEYED,
    COB_KIND_ABSENT,
    COB_KIND_SORT
} cob_file_kind;

typedef struct cob_sort cob_sort;

/* The longest external file name kept (a longer one is cut). */
enum { COB_FILE_NAME_MAX = 1024 };

/* An open file.  `last_offset` and `last_size` locate the record a
 * sequential READ returned (REWRITE replaces it); `line_open` says a print
 * file's last line has not ended yet.  A relative or indexed file is the
 * table `rdd`, opened with `rdd_desc`: the file's description with its
 * name. */
struct cob_file {
    const cob_file_desc *desc;
    cob_file_kind kind;
    int32_t mode;
    char name[COB_FILE_NAME_MAX];
    cob_stream stream;
    cob_rdd_desc rdd_desc;
    cob_rdd_file *rdd;
    cob_sort *sort;
    bool at_end;
    bool read_ok;
    bool line_open;
    /* BEFORE ADVANCING 0 left the line open with a carriage return: the next record prints over it. */
    bool line_returned;
    int64_t last_offset;
    int32_t last_size;
    cob_file *next_open;
};

/* The size of the record the last READ returned. */
static inline int32_t cob_file_record_size(const cob_file *file)
{
    return file->last_size;
}

/* sort.c: the memory a sort holds its records in, their order arrays included (unit tests make it small to
 * exercise the runs and the merge). */
void cob_sort_set_chunk_size(size_t bytes);
/* sort.c: a temporary file made in the current directory under a name no
 * file had (created exclusively, so no other process shares it): its
 * descriptor, its name in `out` (COB_TEMPORARY_NAME_MAX bytes); -1 when
 * none can be made. */
enum { COB_TEMPORARY_NAME_MAX = 32 };
#define COB_TEMPORARY_PREFIX "cobcy-sort-"
int cob_temporary_create(char *out);
/* sort.c: closes every sort still open, its temporary files removed (the end of the run: STOP RUN inside an INPUT
 * or OUTPUT PROCEDURE, a run-time error). */
void cob_sort_finish(void);

#endif
