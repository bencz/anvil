/* An object of unknown array size, used where its size is needed before
 * any declaration gives one (C11 6.5.3.4p1). */
extern int later[];
unsigned long size(void) { return sizeof later; }
int later[4];
int main(void) { return 0; }
