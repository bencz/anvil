/* The execution character set: plain literals in it, the preprocessor in
 * the source's UTF-8, u8 literals in UTF-8 (tests.mk, test-driver). */
#if 'A' == 65 && '[' == 91
const char *const plain = "A[\n\x41" "a" "é_\u00e9";
#endif
const char *const unicode = u8"A[\n";
const char *const joined = "a" u8"[";
const char *function_name(void) { return __func__; }
const int letter = 'a';
const int numeric = '\x41';
const int newline = '\n';
#define SPELL(x) #x
const char *const spelled = SPELL(a"\x41");
#line 1 "f.c"
const char *const file = __FILE__;
