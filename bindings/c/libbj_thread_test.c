/*
 * pthread concurrency test for the libbj C ABI.
 *
 * Runs the same workload with unregistered foreign threads and with threads
 * that call blood_thread_enter()/blood_thread_leave() explicitly. Each worker
 * evaluates a shared program with distinct inputs/options, evaluates a shared
 * regex program (Onig), compiles/frees its own short-lived program, and
 * exercises independent streaming sessions.
 */
#define _POSIX_C_SOURCE 200809L

#include "libbj.h"

#include <pthread.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static bj_program_t shared_prog;
static bj_program_t shared_regex;

static atomic_int failures;

static void thread_fail(int tid, int iter, const char *fmt, ...) {
    va_list ap;
    fprintf(stderr, "FAIL thread=%d iter=%d: ", tid, iter);
    va_start(ap, fmt);
    vfprintf(stderr, fmt, ap);
    va_end(ap);
    fputc('\n', stderr);
    atomic_fetch_add_explicit(&failures, 1, memory_order_relaxed);
}

static int regex_eval(int tid, int iter, const char *input,
                      const char *want, size_t want_len) {
    bj_eval_options opts;
    if (bj_eval_options_init(&opts) != BJ_OK) {
        thread_fail(tid, iter, "options init failed");
        return 0;
    }
    opts.flags = BJ_EVAL_COMPACT;
    uint8_t out[32], err[32];
    bj_eval_info info;
    memset(&info, 0xA5, sizeof info);
    int rc = bj_program_eval(shared_regex, (const uint8_t *)input,
                             strlen(input), &opts, out, sizeof out, err,
                             sizeof err, &info);
    if (rc != BJ_OK || info.out_len != want_len ||
        memcmp(out, want, want_len) != 0 || info.err_len != 0 ||
        info.exit_code != 0) {
        thread_fail(tid, iter,
                    "regex eval rc=%d out_len=%llu err_len=%llu exit=%d",
                    rc, (unsigned long long)info.out_len,
                    (unsigned long long)info.err_len, info.exit_code);
        return 0;
    }
    return 1;
}

static int compile_roundtrip(int tid, int iter, int value) {
    const char *filter = ". * 2";
    char fname[64];
    snprintf(fname, sizeof fname, "thread-%d-%d.jq", tid, iter);
    uint8_t err[512];
    uint64_t elen = 0;
    bj_program_t p = 0;
    int rc = bj_program_compile((const uint8_t *)filter, strlen(filter),
                                (const uint8_t *)fname, strlen(fname), NULL, 0,
                                &p, err, sizeof err, &elen);
    if (rc != BJ_OK || p == 0 || elen != 0) {
        thread_fail(tid, iter,
                    "independent compile rc=%d prog=%d elen=%llu err=%.*s",
                    rc, p != 0, (unsigned long long)elen,
                    (int)(elen < sizeof err ? elen : sizeof err), err);
        return 0;
    }
    bj_eval_options opts;
    bj_eval_options_init(&opts);
    opts.flags = BJ_EVAL_COMPACT;
    char in[32], want[32];
    snprintf(in, sizeof in, "%d\n", value);
    snprintf(want, sizeof want, "%d\n", value * 2);
    uint8_t out[64], err2[64];
    bj_eval_info info;
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(p, (const uint8_t *)in, strlen(in), &opts, out,
                         sizeof out, err2, sizeof err2, &info);
    int ok = rc == BJ_OK && info.out_len == strlen(want) &&
             memcmp(out, want, strlen(want)) == 0 && info.err_len == 0 &&
             info.exit_code == 0;
    if (!ok) {
        thread_fail(tid, iter,
                    "independent eval rc=%d out_len=%llu err_len=%llu exit=%d",
                    rc, (unsigned long long)info.out_len,
                    (unsigned long long)info.err_len, info.exit_code);
    }
    if (bj_program_free(p) != BJ_OK) {
        thread_fail(tid, iter, "independent free failed");
        ok = 0;
    }
