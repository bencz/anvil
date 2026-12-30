#ifndef MCC_CHARSET_H
#define MCC_CHARSET_H

/* The execution character set (-fexec-charset): the bytes plain string
 * literals and character constants have in the program.  Source text is
 * UTF-8; the preprocessor (#if, #include names) works in it. */
typedef enum {
    MCC_CHARSET_TARGET, /* the target's own (mcc_exec_charset) */
    MCC_CHARSET_UTF8,   /* the source's bytes as written */
    MCC_CHARSET_IBM1047,
    MCC_CHARSET_IBM037
} mcc_charset_t;

/* The character set `name` spells (IBM-1047, IBM1047, IBM-037, IBM037,
 * UTF-8, UTF8; any case); false when there is none. */
bool mcc_charset_parse(const char *name, mcc_charset_t *charset);
/* The names -fexec-charset takes, for a message. */
const char *mcc_charset_names(void);

/* A narrow literal's `length` bytes in `charset`: UTF-8 characters
 * converted, the bytes `numeric` flags (an octal or hexadecimal escape's,
 * NULL: none) kept as written.  The result's length goes to *out_length;
 * a character the set lacks is diagnosed at `where`. */
const char *mcc_charset_convert(mcc_context_t *ctx, mcc_charset_t charset, const char *bytes, size_t length, const unsigned char *numeric,
                                size_t *out_length, mcc_location_t where);
/* A plain character constant's code `code` (a character's code point, or
 * with `numeric` an escape's value, kept) in `charset`: one byte, or an
 * error at `where`. */
int mcc_charset_char(mcc_context_t *ctx, mcc_charset_t charset, int code, bool numeric, mcc_location_t where);

/* Whether `charset` is UTF-8, the source's own encoding. */
bool mcc_charset_is_utf8(mcc_charset_t charset);

/* The longest UTF-8 sequence, in bytes. */
enum { MCC_UTF8_MAX = 4 };
/* The code point of the UTF-8 sequence at bytes[*at], *at moved past it;
 * -1 when no well-formed sequence starts there. */
long mcc_utf8_decode(const unsigned char *bytes, size_t length, size_t *at);
/* The UTF-8 bytes of the code point `code` into bytes[0..3]; their count. */
size_t mcc_utf8_encode(unsigned long code, unsigned char *bytes);

#endif
