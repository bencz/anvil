/* An operand #if does not evaluate is still parsed: a syntax error there is reported. */
#if 0 && )
#endif
int main(void) { return 0; }
