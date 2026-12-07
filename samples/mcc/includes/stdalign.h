/*
 * stdalign.h - Alignment (C11 7.15)
 * MCC Standard Library Header.  C23 makes alignas and alignof keywords.
 */

#ifndef _STDALIGN_H
#define _STDALIGN_H

#if !defined(__STDC_VERSION__) || __STDC_VERSION__ < 202311L
#define alignas _Alignas
#define alignof _Alignof
#endif

#define __alignas_is_defined 1
#define __alignof_is_defined 1

#endif /* _STDALIGN_H */
