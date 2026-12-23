/* mcc-flags: -std=c99 -fsyntax-only */
/* A shift count in an integer constant expression is checked at its own
 * type, before any conversion: counts that would truncate to a valid one
 * (2^32, -2^32) are out of range as much as 33 and -1 are; 30 as a long long is not. */
enum { HIGH = 1 << 4294967296LL, NEGATIVE_HIGH = 1 << -4294967296LL, PAST = 1 << 33L, NEGATIVE = 1 >> -1, VALID = 1 << 30LL };
