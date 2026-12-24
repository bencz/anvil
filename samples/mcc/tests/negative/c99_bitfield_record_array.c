/* MCC rejects bit-fields; an array of the rejected record must be diagnosed,
 * not crash the parser (a csmith program, tests/fuzz_csmith.py). */
struct S0 {
    signed f0 : 7;
    unsigned f1 : 3;
};

static struct S0 g_records[2][3];

int main(void)
{
    return g_records[1][2].f1;
}
