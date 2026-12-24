/* C23: an empty parameter list declares no parameters, so the call has one
 * argument too many. */
int f();

int g(void)
{
    return f(1);
}
