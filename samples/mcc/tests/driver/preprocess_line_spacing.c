/* mcc -E keeps the tokens of two lines apart where a macro expansion starts a line, __LINE__ and __FILE__ by a space. */
#define NAME value
#define WRAP(a) [a]
int
NAME;
int WRAP(
NAME);
int
__LINE__;
int
__FILE__;
