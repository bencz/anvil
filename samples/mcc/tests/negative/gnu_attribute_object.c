/* cold names a function that rarely runs, not an object. */
__attribute__((cold)) int counter;

int main(void)
{
    return counter;
}
