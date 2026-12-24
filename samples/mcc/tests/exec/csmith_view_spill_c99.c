/* Reduced from csmith seed 1117 (tests/fuzz_csmith.py): on i386 at -O1,
 * p_23 had two views in its register (the 16-bit argument and the copy
 * masked with 4294967295UL); relieving a scratch register shortage spilled
 * p_23 alone, which left both views, defined apart, in one register, and
 * the allocation verifier rejected the function. */
#include <stdio.h>
#include <stdlib.h>

int safe_lshift_func_int32_t_s_s(int);
char safe_rshift_func_uint8_t_u_u(char);
short safe_add_func_uint16_t_u_u(short);
short safe_sub_func_uint16_t_u_u(short, short);

int g_30;
long long g_101_0;

long func_22()
{
    unsigned trans_tmp_13 = 0;
    int p_23 = 0;
    short l_35 = 0xA381L;
    for (;; p_23 = 0) {
        int *l_29 = &g_30;
        int l_36;
        int l_136;
        {
            safe_sub_func_uint16_t_u_u(p_23, p_23 & 4294967295UL);
            {
                for (; 0; l_35 = safe_add_func_uint16_t_u_u(l_35)) {
                    int **l_138 = &l_29;
                    {
                        {
                            {
                                {
                                    {
                                        l_36 = trans_tmp_13 >= g_101_0;
                                        safe_lshift_func_int32_t_s_s(l_36);
                                    }
                                    safe_rshift_func_uint8_t_u_u(p_23);
                                }
                            }
                        }
                        (*l_29);
                    }
                    (*l_138) = &l_136;
                }
            }
        }
    }
}

int sink;

short safe_sub_func_uint16_t_u_u(short a, short b)
{
    sink += a - b + 1;
    if (sink == 5) {
        printf("%d\n", sink);
        exit(0);
    }
    return a - b;
}

int safe_lshift_func_int32_t_s_s(int a)
{
    sink += a;
    fflush(stdout);
    return a;
}

char safe_rshift_func_uint8_t_u_u(char a)
{
    sink += a;
    fflush(stdout);
    return a;
}

short safe_add_func_uint16_t_u_u(short a)
{
    sink++;
    fflush(stdout);
    return a + 1;
}

int main(void)
{
    return (int)func_22();
}
