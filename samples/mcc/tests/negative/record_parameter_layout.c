/* A parameter whose record type cannot be laid out: the declarator has no
 * type, and the error ends the compile without a crash (min-errors: 2, max-errors: 2). */
struct incomplete;
int takes(struct { struct incomplete member; } value);
typedef int callback(void);
int also(struct { callback member; } value);
int after;
