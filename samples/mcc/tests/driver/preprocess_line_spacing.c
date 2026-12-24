/* mcc -E keeps the tokens of two lines apart where a macro expansion starts a line. */
#define NAME value
#define WRAP(a) [a]
int
NAME;
int WRAP(
NAME);
