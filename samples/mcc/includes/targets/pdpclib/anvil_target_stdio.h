#ifndef MCC_TARGET_STDIO_H
#define MCC_TARGET_STDIO_H

/* PDPCLIB, the C library of GCCMVS under MVS: the standard streams are
 * reached through functions (its stdio.h). */
FILE **__gtin(void);
FILE **__gtout(void);
FILE **__gterr(void);

#define stdin (*(__gtin()))
#define stdout (*(__gtout()))
#define stderr (*(__gterr()))

#endif
