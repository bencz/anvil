/* A malformed #pragma pack is refused, not ignored. */
#pragma pack(push, 1
struct open { char c; int i; };

int main(void) { return 0; }
