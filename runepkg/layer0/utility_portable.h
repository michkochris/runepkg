/******************************************************************************
- Filename:    utility_portable.h
- Author:      <michkochris@gmail.com>
- Date:        2025-01-04
- Description: Cross-platform portability definitions and C89/C90 standard compatibility layer
- LICENSE:     GPLv3
-
- GPLv3 is the platinum shield of open source software and freedom.
- Turning code into a permanent public asset that protects builders and users
- from patent warfare and locked-down hardware.
-
 ******************************************************************************/

#ifndef UTILITY_PORTABLE_H
#define UTILITY_PORTABLE_H

#if !defined(_POSIX_C_SOURCE) && !defined(_GNU_SOURCE) && !defined(_XOPEN_SOURCE)
#define _POSIX_C_SOURCE 200809L
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <unistd.h>
#include <time.h>
#include <fcntl.h>
#include <errno.h>

/* Detect C99 or later, or GCC/Clang with <stdint.h> */
#if (defined(__STDC_VERSION__) && __STDC_VERSION__ >= 199901L) || defined(__GNUC__) || defined(__clang__)
#include <stdint.h>
#include <stddef.h>
#else
/* Strict C89/C90 fallback */
#include <stddef.h>

typedef unsigned char      uint8_t;
typedef signed char        int8_t;
typedef unsigned short     uint16_t;
typedef signed short       int16_t;
typedef unsigned int       uint32_t;
typedef signed int         int32_t;

#ifdef _MSC_VER
typedef unsigned __int64   uint64_t;
typedef __int64            int64_t;
#else
typedef unsigned long      uint64_t;
typedef long               int64_t;
#endif
#endif

#ifndef UTILITY_TRUE
#define UTILITY_TRUE  1
#endif

#ifndef UTILITY_FALSE
#define UTILITY_FALSE 0
#endif

#ifndef SIZE_MAX
#define SIZE_MAX ((size_t)-1)
#endif

/*
 * Strict ISO C89/C90 64-bit constant constructors (zero ULL/LL suffixes).
 * Safe on both 32-bit ILP32 and 64-bit LP64 targets under -std=c89 -Wpedantic.
 */
#ifndef UTILITY_U64_C
#define UTILITY_U64_C(hi, lo) \
    ((((uint64_t)((uint32_t)(hi))) << 32) | ((uint64_t)((uint32_t)(lo))))
#endif

#ifndef UTILITY_I64_C
#define UTILITY_I64_C(hi, lo) ((int64_t)UTILITY_U64_C((hi), (lo)))
#endif

/*
 * Strict ISO C89/C90 compile-time assertion (use at file scope or top of block).
 */
#ifndef UTILITY_STATIC_ASSERT
#define UTILITY_STATIC_ASSERT_JOIN2(a, b) a##b
#define UTILITY_STATIC_ASSERT_JOIN(a, b)  UTILITY_STATIC_ASSERT_JOIN2(a, b)
#define UTILITY_STATIC_ASSERT(cond, name) \
    typedef char UTILITY_STATIC_ASSERT_JOIN(utility_static_assert_, name)[(cond) ? 1 : -1]
#endif

#endif /* UTILITY_PORTABLE_H */
