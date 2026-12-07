/* A static object aligned beyond what the object format places (64 KiB in
 * ELF): refused. */
static _Alignas(131072) char page[4];
int main(void) { return page[0]; }
