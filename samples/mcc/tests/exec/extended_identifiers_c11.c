/* Identifiers of UTF-8 characters (C11 Annex D), spelled raw and as
 * universal character names: one identifier either way, through external
 * and internal symbols, a function's name (__func__), macros, stringizing
 * and token pasting. */
#include <stdio.h>
#include <string.h>

#define STRING(x) #x
#define SPELL(x) STRING(x)
#define PASTE(a, b) a##b
#define dobro(x) ((x) * 2)

extern int água;
extern int \u00e1gua;
int água = 3;
static int contagem_ç = 10;
const char *nome_função;

int fé(int n);

static int somação(int a, int b)
{
    nome_função = __func__;
    return a + b;
}

int fé(int n)
{
    return somação(n, água) + contagem_ç;
}

int (*ponteiro)(int) = fé;

int main(void)
{
    int PASTE(valor, é) = dobro(fé(1));
    printf("%d %d %d\n", valoré, ponteiro(2), água);
    printf("%s %s\n", SPELL(água), nome_função);
    printf("%d %d\n", (int)strlen(STRING(água)), (int)strlen(nome_função));
    printf("%s\n", SPELL(PASTE(f, é)));
    printf("%d %d\n", \u00e1gua + f\u00e9(0), (int)strlen(STRING(\u00e1gua)));
    return 0;
}
