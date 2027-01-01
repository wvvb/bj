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
    return ok;
}

static int session_roundtrip(int tid, int iter, int a, int b) {
    bj_eval_options opts;
    bj_eval_options_init(&opts);
    opts.flags = BJ_EVAL_COMPACT;
    bj_session_t s = 0;
    if (bj_session_new(shared_prog, &opts, &s) != BJ_OK || s == 0) {
        thread_fail(tid, iter, "session_new failed");
        return 0;
    }
    char in[64];
    int in_len = snprintf(in, sizeof in, "[%d,%d]\n", a, b);
    if (bj_session_feed(s, (const uint8_t *)in, (size_t)in_len, 1) != BJ_OK) {
        thread_fail(tid, iter, "session_feed failed");
        bj_session_free(s);
        return 0;
    }
    char want[64];
    int want_len = snprintf(want, sizeof want, "[%d,%d]\n", 2 * a, 2 * b);
    uint8_t out[128], err[64];
    int64_t n = bj_session_pull_out(s, out, sizeof out);
    if (n != want_len || memcmp(out, want, (size_t)want_len) != 0) {
        thread_fail(tid, iter,
                    "session pull n=%lld want=%d out=%.*s", (long long)n,
                    want_len, (int)(n > 0 ? n : 0), out);
        bj_session_free(s);
        return 0;
    }
    if (bj_session_pull_out(s, out, sizeof out) != 0 ||
        bj_session_pull_err(s, err, sizeof err) != 0 ||
        bj_session_done(s) != 1 ||
        bj_session_status(s) != BJ_OK) {
        thread_fail(tid, iter, "session final state mismatch");
        bj_session_free(s);
        return 0;
    }
    bj_eval_info info;
    memset(&info, 0xA5, sizeof info);
    if (bj_session_info(s, &info) != BJ_OK ||
        info.out_len != (uint64_t)want_len || info.err_len != 0 ||
        info.exit_code != 0 || info.halted != 0 ||
        info.had_runtime_error != 0 || info.had_parse_error != 0 ||
        info.had_output_error != 0) {
        thread_fail(tid, iter, "session info mismatch");
        bj_session_free(s);
        return 0;
    }
    if (bj_session_free(s) != BJ_OK ||
        bj_session_free(s) != BJ_ERR_INVALID_HANDLE) {
        thread_fail(tid, iter, "session free failed");
        return 0;
    }
    return 1;
}

struct WorkerArg {
    int tid;
    int use_enter;
    int iterations;
};

static void *worker(void *arg) {
    struct WorkerArg *a = (struct WorkerArg *)arg;
    if (a->use_enter) {
        int rc = blood_thread_enter();
        if (rc != 0) {
            thread_fail(a->tid, -1, "blood_thread_enter returned %d", rc);
            return NULL;
        }
    }

    int failures_before = atomic_load_explicit(&failures, memory_order_relaxed);
    for (int i = 0; i < a->iterations; i++) {
        int v = a->tid * 1000 + i;
        int w = v + 1;
        bj_eval_options opts;
        bj_eval_options_init(&opts);
        int mode = i % 3;
        if (mode == 0)
            opts.flags = BJ_EVAL_COMPACT;
        else if (mode == 2)
            opts.indent = 4;

        char in[64];
        int in_len = snprintf(in, sizeof in, "[%d,%d]\n", v, w);
        char want[128];
        int want_len;
        if (mode == 0) {
            want_len = snprintf(want, sizeof want, "[%d,%d]\n", 2 * v, 2 * w);
        } else if (mode == 1) {
            want_len = snprintf(want, sizeof want,
                                "[\n  %d,\n  %d\n]\n", 2 * v, 2 * w);
        } else {
            want_len = snprintf(want, sizeof want,
                                "[\n    %d,\n    %d\n]\n", 2 * v, 2 * w);
        }
        uint8_t out[256], err[128];
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        int rc = bj_program_eval(shared_prog, (const uint8_t *)in,
                                 (size_t)in_len, &opts, out, sizeof out, err,
                                 sizeof err, &info);
        if (rc != BJ_OK || info.out_len != (uint64_t)want_len ||
            memcmp(out, want, (size_t)want_len) != 0 || info.err_len != 0 ||
            info.exit_code != 0 || info.halted != 0 ||
            info.had_runtime_error != 0 || info.had_parse_error != 0 ||
            info.had_output_error != 0) {
            thread_fail(a->tid, i,
                        "eval rc=%d out_len=%llu want=%d err_len=%llu exit=%d",
                        rc, (unsigned long long)info.out_len, want_len,
                        (unsigned long long)info.err_len, info.exit_code);
            if (atomic_load_explicit(&failures, memory_order_relaxed) >
                failures_before + 16)
                break;
            continue;
        }

        if (i % 10 == 0) {
            if (!regex_eval(a->tid, i, "\"aaa\"\n", "true\n", 5))
                break;
            if (!regex_eval(a->tid, i, "\"bbb\"\n", "false\n", 6))
                break;
            if (!compile_roundtrip(a->tid, i, v))
                break;
        }
        if (i % 25 == 0) {
            if (!session_roundtrip(a->tid, i, v, w))
                break;
        }
    }

    if (a->use_enter)
        blood_thread_leave();
    return NULL;
}

static int run_round(int use_enter, int nthreads, int iterations) {
    pthread_t th[16];
    struct WorkerArg args[16];
    if (nthreads > 16)
        nthreads = 16;
    for (int i = 0; i < nthreads; i++) {
        args[i].tid = i;
        args[i].use_enter = use_enter;
        args[i].iterations = iterations;
        if (pthread_create(&th[i], NULL, worker, &args[i]) != 0) {
            fprintf(stderr, "pthread_create failed\n");
            return 0;
        }
    }
    for (int i = 0; i < nthreads; i++)
        pthread_join(th[i], NULL);
    return 1;
}

#include "libbj_thread_stress.inc"

int main(void) {
    if (bj_abi_version() != BJ_ABI_VERSION) {
        fprintf(stderr, "abi version mismatch\n");
        return 1;
    }
    const char *map_filter = "map(. * 2)";
    const char *regex_filter = "test(\"^a+$\")";
    uint8_t err[512];
    uint64_t elen = 0;
    int rc = bj_program_compile((const uint8_t *)map_filter, strlen(map_filter),
                                NULL, 0, NULL, 0, &shared_prog, err,
                                sizeof err, &elen);
    if (rc != BJ_OK || shared_prog == 0) {
        fprintf(stderr, "shared compile failed rc=%d\n", rc);
        return 1;
    }
    rc = bj_program_compile((const uint8_t *)regex_filter,
                            strlen(regex_filter), NULL, 0, NULL, 0,
                            &shared_regex, err, sizeof err, &elen);
    if (rc != BJ_OK || shared_regex == 0) {
        fprintf(stderr, "regex compile failed rc=%d\n", rc);
        bj_program_free(shared_prog);
        return 1;
    }

    atomic_init(&failures, 0);
    const int nthreads = 6;
    const int iterations = 100;
    int ok = 1;
    /* Unregistered foreign threads, then explicitly registered threads. */
    for (int round = 0; round < 3 && ok; round++)
        ok = run_round(0, nthreads, iterations);
    for (int round = 0; round < 2 && ok; round++)
        ok = run_round(1, nthreads, iterations);

    run_extra_stress();

    bj_program_free(shared_regex);
    bj_program_free(shared_prog);

    int f = atomic_load_explicit(&failures, memory_order_relaxed);
    if (!ok || f != 0) {
        fprintf(stderr, "libbj_thread_test: %d failure(s)\n", f);
        return 1;
    }
    printf("libbj_thread_test: OK (5 rounds, %d threads x %d evals, "
           "unregistered + blood_thread_enter/leave; TZ/env race, free race, "
           "huge pull status stress)\n",
           nthreads, iterations);
    return 0;
}
