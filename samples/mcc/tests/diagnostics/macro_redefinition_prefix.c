/* mcc-flags: -std=c23 -fsyntax-only */
/* A redefinition compares the replacement lists by spelling and white
 * space between the tokens (C11 6.10.3p2): a literal's encoding prefix
 * counts, so the second W differs, and so do the second S, B (a digraph is
 * not its punctuator's spelling), F and G (a comment is white space); the
 * identical redefinitions of N, C, T, D and H (C23 for the digit separator,
 * the amount of white space aside) draw nothing; ## stands at neither end
 * of a replacement list (C11 6.10.3.3p1). */
#define W L"x"
#define W "x"
#define N L"x" u8"y" 1'0
#define N L"x" u8"y" 1'0
#define C u'c'
#define C u'c'
#define S 1+2
#define S 1 + 2
#define T 1 + 2
#define T 1    +  2
#define B [
#define B <:
#define D <: %:%: x
#define D <:  %:%: x
#define F(x) #x
#define F(x) # x
#define G x/**/y
#define G xy
#define H x/**/y
#define H x y
int x;
