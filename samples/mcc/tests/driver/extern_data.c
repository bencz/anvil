/* Data of another unit: how the code reaches it follows the relocation model. */
extern int shared_value;

int read_shared(void)
{
    return shared_value;
}
