/* Declarations with several declarators start each one from the
 * declaration specifiers: an array or pointer typedef keeps its shape in
 * every declarator, a function pointer's declarator does not leak into the
 * next, struct fields declared together keep their own pointers, and a
 * struct or enum specifier lends no pointer to the declarators after the
 * first. */
#include <stdio.h>

typedef short quad_t[4];
typedef quad_t pair_of_quads_t[2], *quad_ptr_t;

struct record {
    quad_t low, high;
    int *first, *second, count;
    char tag;
    struct record *next, *previous;
    void *(*make)(int), *spare;
};

enum shade { DARK, LIGHT };
typedef struct record *record_ptr, *record_ptrs[2];

static int cell;

static void *made(int n)
{
    return n ? (void *)&cell : 0;
}

static int seven(void)
{
    return 7;
}

int main(void)
{
    quad_t first, second, *through = &second;
    second[3] = 11;
    first[0] = (short)((*through)[3] + 1);

    pair_of_quads_t grid;
    quad_ptr_t row = &grid[1];
    grid[1][2] = 5;

    int (*call)(void) = seven, plain = 3, array[2] = {1, 2}, *cursor = array + 1;
    char letters[3] = "ab", letter = 'z';

    printf("%d %d %d %d\n", first[0], second[3], (*row)[2], (int)sizeof(grid));
    printf("%d %d %d %d\n", call(), plain, *cursor, (int)sizeof(first));
    printf("%s %c %d\n", letters, letter, (int)sizeof(letters));

    struct record r;
    r.first = &plain;
    r.second = r.first;
    r.count = *r.second + 1;
    r.high[3] = 6;
    r.tag = 'q';
    printf("%d %d %c %d\n", r.count, r.high[3], r.tag, (int)sizeof(struct record));

    struct record *head = &r, *tail = &r, spare_record;
    enum shade *shade_ptr = 0, shade = LIGHT;
    record_ptr one = &r;
    record_ptrs two = {&r, &spare_record};
    r.next = tail;
    r.previous = head;
    r.make = made;
    r.spare = r.make(1);
    spare_record.count = 41;
    shade_ptr = &shade;
    printf("%d %d %d %d %d %d\n", r.next == r.previous, r.spare != 0, two[1]->count, one->count, (int)*shade_ptr, (int)sizeof(spare_record));
    return 0;
}
