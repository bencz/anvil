/* typeof_unqual of a qualified struct object names the unqualified type for
 * that declaration only: the object keeps its volatile (its store survives
 * longjmp) and its const. */
#include <setjmp.h>
#include <stdio.h>

struct box {
    int v;
};

static jmp_buf env;
static const struct box fixed = {7};

static void jump(void)
{
    longjmp(env, 1);
}

int main(void)
{
    volatile struct box b = {0};
    typeof_unqual(b) plain = b;
    typeof_unqual(fixed) copy = fixed;
    plain.v += 1;
    copy.v += 1;
    if (setjmp(env)) {
        printf("%d %d %d %d\n", b.v, plain.v, copy.v, fixed.v);
        return 0;
    }
    b.v = 42;
    jump();
    return 1;
}
