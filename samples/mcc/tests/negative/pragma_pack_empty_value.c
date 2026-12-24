/* A comma in #pragma pack(push, ...) is followed by a label or a value. */
#pragma pack(push,)
struct open { char c; int i; };

int main(void) { return 0; }
