/* Zero-length arrays are a GNU extension (docs/C_STANDARDS.md): an ISO
 * mode rejects a typedef, a member, an automatic object and a sizeof
 * operand of one (min-errors: 4, max-errors: 4). */
typedef int nothing[0];

struct tail {
    int n;
    int t[0];
};

int sizes(void)
{
    int none[0];
    return (int)sizeof(int[0]) + (int)sizeof none;
}
