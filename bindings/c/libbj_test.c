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

/* ----------------------------------------------------------------------- */
/* Shared scratch for convenience eval checks                              */
/* ----------------------------------------------------------------------- */

static uint8_t eval_out[1u << 20];
static uint8_t eval_err[1u << 20];
static bj_eval_info eval_info;

static int eval_once(bj_program_t prog, const void *input, size_t input_len,
                     const bj_eval_options *opts) {
    memset(&eval_info, 0xA5, sizeof eval_info);
    return bj_program_eval(prog, (const uint8_t *)input, input_len, opts,
                           eval_out, sizeof eval_out, eval_err, sizeof eval_err,
                           &eval_info);
}

#define CHECK_OUT(want, want_len)                                              \
    check_bytes(__FILE__, __LINE__, "out", eval_out,                          \
                (size_t)eval_info.out_len, (want), (want_len))
#define CHECK_OUT_LIT(lit) CHECK_OUT((lit), sizeof(lit) - 1)
#define CHECK_OUT_STR(s) CHECK_OUT((s), strlen(s))
#define CHECK_ERR(want, want_len)                                              \
    check_bytes(__FILE__, __LINE__, "err", eval_err,                          \
                (size_t)eval_info.err_len, (want), (want_len))
#define CHECK_ERR_LIT(lit) CHECK_ERR((lit), sizeof(lit) - 1)
#define CHECK_ERR_STR(s) CHECK_ERR((s), strlen(s))

static void check_info_zero_flags(const char *file, int line, int exit_code) {
    if (eval_info.exit_code != exit_code || eval_info.halted != 0 ||
        eval_info.had_runtime_error != 0 || eval_info.had_parse_error != 0 ||
        eval_info.had_output_error != 0 || eval_info.reserved != 0) {
        fail_msg(file, line,
                 "info mismatch: exit=%d (want %d) halted=%u runtime=%u "
                 "parse=%u output=%u reserved=%" PRIu64,
                 eval_info.exit_code, exit_code, eval_info.halted,
                 eval_info.had_runtime_error, eval_info.had_parse_error,
                 eval_info.had_output_error, eval_info.reserved);
    }
}

static void expect_ok_at(const char *file, int line, bj_program_t prog,
                         const void *in, size_t in_len,
