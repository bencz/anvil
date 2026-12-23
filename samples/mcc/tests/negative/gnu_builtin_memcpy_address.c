/* A memory builtin can only be called: it has no address. */
void *(*copy)(void *, const void *, unsigned long) = &__builtin_memcpy;
