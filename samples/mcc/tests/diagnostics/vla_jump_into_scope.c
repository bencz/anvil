/* mcc-flags: -std=c99 -o /dev/null */
/* A jump into the scope of a variable-length array is a constraint
 * violation (C11 6.8.4.2p2, 6.8.6.1p1), as clang reports; jumps out of one
 * are fine. */
void use(char *);

void case_after_array(int x, int n)
{
    switch (x) {
    case 0:;
        char a[n];
        use(a);
        break;
    case 1:
        use(0);
    }
}

void forward_past_array(int x, int n)
{
    {
        if (x)
            goto later;
        char a[n];
        use(a);
    later:
        use(0);
    }
}

void backward_into_closed_scope(int n)
{
    {
        char a[n];
    again:
        use(a);
    }
    goto again;
}

void jumps_out(int n, int x)
{
    char a[n];
    switch (x) {
    case 1:
        use(a);
        break;
    }
    {
        char b[n];
        if (x)
            goto out;
        use(b);
    }
out:
    use(a);
}
