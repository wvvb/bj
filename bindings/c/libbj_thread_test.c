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
