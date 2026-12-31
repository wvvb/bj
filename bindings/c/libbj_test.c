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
        if (!(cond))                                                           \
            fail_at(__FILE__, __LINE__, #cond);                                \
    } while (0)

#define CHECK_INT(got, want)                                                   \
    do {                                                                       \
        long long g_ = (long long)(got);                                       \
        long long w_ = (long long)(want);                                      \
        if (g_ != w_)                                                          \
            fail_msg(__FILE__, __LINE__, "%s = %lld, want %lld", #got, g_, w_);\
    } while (0)

static void check_bytes(const char *file, int line, const char *label,
                        const void *got, size_t got_len,
                        const void *want, size_t want_len) {
    const uint8_t *g = (const uint8_t *)got;
    const uint8_t *w = (const uint8_t *)want;
    if (got_len == want_len &&
        (want_len == 0 || memcmp(g, w, want_len) == 0)) {
        return;
    }
    failures++;
    fprintf(stderr,
            "FAIL %s:%d: %s bytes mismatch: got_len=%zu want_len=%zu\n",
            file, line, label, got_len, want_len);
    size_t show = got_len < 96 ? got_len : 96;
    fprintf(stderr, "  got :");
    for (size_t i = 0; i < show; i++)
        fprintf(stderr, " %02x", g[i]);
    if (got_len > show)
        fprintf(stderr, " ...");
    fputc('\n', stderr);
    show = want_len < 96 ? want_len : 96;
    fprintf(stderr, "  want:");
    for (size_t i = 0; i < show; i++)
        fprintf(stderr, " %02x", w[i]);
    if (want_len > show)
        fprintf(stderr, " ...");
    fputc('\n', stderr);
}

