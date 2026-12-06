/* Struct tags name one type: a struct pointing to itself, a tag declared
 * before its definition and used in between, function pointer members with
 * prototypes (arguments converted to the parameter types), enum constants
 * declared once by a typedef with several names or by a variable, pointer
 * qualifiers in any order on members, and array sizes given by sizeof. */
#include <stdio.h>

struct file;
struct ops {
    int (*open)(struct file *f, int mode);
    double (*scale)(float factor, char offset);
};
struct file {
    int fd;
    struct ops *ops;
};
struct node {
    int value;
    struct node *next, *previous;
};
struct counter {
    int count;
    int (*step)(struct counter *self, long by);
    int *volatile const watched;
    char *restrict const label;
};

typedef enum { RED, GREEN, BLUE } color_t, colour_t;
enum level { LOW = 2, HIGH = 9 } current = HIGH;

static const char greeting[] = "hello";
static char copy[sizeof greeting];

static int opener(struct file *f, int mode)
{
    return f->fd * 10 + mode;
}

static double scaler(float factor, char offset)
{
    return factor * 2.0 + offset;
}

static int stepper(struct counter *self, long by)
{
    self->count += (int)by;
    return self->count;
}

int main(void)
{
    struct node third = {3, 0, 0}, second = {2, &third, 0}, first = {1, &second, 0};
    third.previous = &second;
    second.previous = &first;
    int sum = 0;
    for (struct node *n = &first; n; n = n->next)
        sum = sum * 10 + n->value;
    printf("list %d %d\n", sum, first.next->next->previous->value);

    struct ops ops = {opener, scaler};
    struct file file = {4, &ops};
    printf("ops %d %d\n", file.ops->open(&file, 7), (int)(file.ops->scale(1.25f, 3) * 100));

    int seen = 5;
    char name[] = "c";
    struct counter counter = {10, stepper, &seen, name};
    counter.step(&counter, 5);
    printf("counter %d %d %s\n", counter.step(&counter, 2), *counter.watched, counter.label);

    color_t c = BLUE;
    colour_t d = GREEN;
    printf("enums %d %d %d %d\n", (int)c, (int)d, (int)current, (int)LOW);

    int numbers[6];
    int doubled[sizeof numbers / sizeof numbers[0] * 2] = {0};
    doubled[11] = 4;
    for (int i = 0; i < (int)sizeof copy; i++)
        copy[i] = greeting[i];
    printf("sizes %d %d %d %s\n", (int)sizeof doubled, doubled[11], (int)sizeof copy, copy);
    return 0;
}
