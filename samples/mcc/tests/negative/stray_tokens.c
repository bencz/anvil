/* Stray tokens where no declaration, member or statement begins: each run
 * is reported and skipped up to the next declaration, member, statement,
 * ';' or '}', which is kept, so the errors stay few instead of repeating up
 * to the error limit or swallowing the enclosing block; outside every block
 * and record a run of '}' closes nothing and is one run (max-errors: 8). */
int before;
}}}
struct record {
    int first;
    ) ) ) ) ) ) ) )
    int second;
};
int body(void)
{
    int value = 1;
    ]
    return value;
}
int closes(void)
{
    int value = 2;
    ]
}
int after(void)
{
    return 0;
}
