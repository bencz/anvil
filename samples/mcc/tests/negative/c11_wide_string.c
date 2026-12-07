/* Wide string literals need wchar_t, char16_t and char32_t arrays, which MCC
 * does not build: refused rather than taken as narrow strings. */
int main(void) { const char *s = (const char *)L"ab"; return s[0]; }
