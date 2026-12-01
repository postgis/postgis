/******************************************************************************
 *
 * Project:  PostGIS
 * Purpose:  Error-path jumps for the fuzzers, portable to GCC on MinGW
 *
 ******************************************************************************
 * This program is free software; you can redistribute it and/or
 * modify it under the terms of the GNU General Public License
 * as published by the Free Software Foundation; either version 2
 * of the License, or (at your option) any later version.
 *
 ****************************************************************************/

#ifndef POSTGIS_FUZZER_JMP_H
#define POSTGIS_FUZZER_JMP_H

#include <setjmp.h>

/* The fuzzers report library errors by jumping back to the start of
 * LLVMFuzzerTestOneInput. A binary built by GCC on MinGW (mingw64, ucrt64)
 * died with exit status 127 on its first such jump (seen on the CI runner)
 * when it used the C runtime's setjmp/longjmp, which unwinds the stack through
 * the Windows exception tables. The compiler's own __builtin_setjmp and
 * __builtin_longjmp pair does not do that. Not used everywhere: clang and
 * other platforms keep the standard setjmp/longjmp, which sanitizers and
 * OSS-Fuzz expect. */
#if defined(__MINGW32__) && defined(__GNUC__) && !defined(__clang__)
typedef void *postgis_fuzzer_jmp_buf[5];
#define POSTGIS_FUZZER_SETJMP(buf) __builtin_setjmp(buf)
#define POSTGIS_FUZZER_LONGJMP(buf) __builtin_longjmp((buf), 1)
#else
typedef jmp_buf postgis_fuzzer_jmp_buf;
#define POSTGIS_FUZZER_SETJMP(buf) setjmp(buf)
#define POSTGIS_FUZZER_LONGJMP(buf) longjmp((buf), 1)
#endif

#endif
