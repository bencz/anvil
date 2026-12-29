/* pure names a function that reads memory only, not an object. */
__attribute__((pure)) int counter;

int main(void)
{
    return counter;
}
