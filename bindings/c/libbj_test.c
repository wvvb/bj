/*
 * C ABI test suite for libbj.
 *
 * Exercises only the public ABI in include/libbj.h: compile/eval buffer
 * protocol, output modes, compile config, input modes, runtime/parse/halt
 * errors, exit codes, incremental sessions, handle lifecycle, and buffer
 * sizing. Expected byte strings match jq 1.8.2 and the Blood core tests.
 */
#if defined(__APPLE__)
#define _DARWIN_C_SOURCE
#else
#define _POSIX_C_SOURCE 200809L
#endif

#include "libbj.h"

#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int failures;

static void fail_msg(const char *file, int line, const char *fmt, ...) {
    va_list ap;
    fprintf(stderr, "FAIL %s:%d: ", file, line);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    failures++;
}

static void fail_at(const char *file, int line, const char *what) {
    fail_msg(file, line, "%s", what);
}

#define CHECK(cond)                                                            \
    do {                                                                       \
