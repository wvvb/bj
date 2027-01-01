/*
 * Extra libbj pthread stress cases for libbj_thread_test.c:
 *  - TZ/env/JQ_COLORS data-race check (UTC strftime must not mutate TZ)
 *  - bj_program_free racing concurrent eval/session_info (retire, no leak)
 *  - bj_session_pull_out returning drained bytes before a later status error
 *  - bj_session_free returning BJ_ERR_BUSY while the session box is locked
 */
#include <unistd.h>

static bj_program_t stress_compile(const char *filter, const char *what) {
    uint8_t err[256];
    uint64_t elen = 0;
    bj_program_t p = 0;
    int rc = bj_program_compile((const uint8_t *)filter, strlen(filter), NULL,
                                0, NULL, 0, &p, err, sizeof err, &elen);
    if (rc != BJ_OK || p == 0) {
        thread_fail(-1, 0, "%s compile rc=%d err=%.*s", what, rc,
                    (int)(elen < sizeof err ? elen : sizeof err), err);
        return 0;
    }
    return p;
}

struct StressTzArg {
    bj_program_t tz_prog;
    bj_program_t env_prog;
    bj_program_t color_prog;
    int tid;
    int iters;
};

static void *stress_tz_worker(void *vp) {
    struct StressTzArg *a = (struct StressTzArg *)vp;
    if (blood_thread_enter() != 0) {
        thread_fail(a->tid, -1, "stress tz enter failed");
        return NULL;
    }
    bj_eval_options opts;
    bj_eval_options_init(&opts);
    uint8_t out[64], err[64];
    const uint8_t in[] = "null\n";
    const char *want_tz = "+0000 UTC 1731627341\n";
    const char *want_env = "\"Asia/Tokyo\"\n";
    for (int i = 0; i < a->iters; i++) {
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        int mode = i % 3;
        int rc;
        if (mode == 0) {
            opts.flags = BJ_EVAL_COMPACT | BJ_EVAL_RAW | BJ_EVAL_NULL_INPUT;
            rc = bj_program_eval(a->tz_prog, in, sizeof in - 1, &opts, out,
                                 sizeof out, err, sizeof err, &info);
            if (rc != BJ_OK || info.out_len != strlen(want_tz) ||
                memcmp(out, want_tz, strlen(want_tz)) != 0 ||
                info.err_len != 0) {
                thread_fail(a->tid, i,
                            "tz eval rc=%d out_len=%llu err=%.*s", rc,
                            (unsigned long long)info.out_len,
                            (int)(info.err_len < sizeof err ? info.err_len : sizeof err),
                            err);
                break;
            }
        } else if (mode == 1) {
            opts.flags = BJ_EVAL_COMPACT | BJ_EVAL_NULL_INPUT;
            rc = bj_program_eval(a->env_prog, in, sizeof in - 1, &opts, out,
                                 sizeof out, err, sizeof err, &info);
            if (rc != BJ_OK || info.out_len != strlen(want_env) ||
                memcmp(out, want_env, strlen(want_env)) != 0 ||
                info.err_len != 0) {
                thread_fail(a->tid, i,
                            "env eval rc=%d out_len=%llu err=%.*s", rc,
                            (unsigned long long)info.out_len,
                            (int)(info.err_len < sizeof err ? info.err_len : sizeof err),
                            err);
                break;
            }
        } else {
            opts.flags = BJ_EVAL_COMPACT | BJ_EVAL_COLOR | BJ_EVAL_NULL_INPUT;
            rc = bj_program_eval(a->color_prog, in, sizeof in - 1, &opts, out,
                                 sizeof out, err, sizeof err, &info);
            if (rc != BJ_OK || info.out_len != 0 || info.err_len != 0) {
                thread_fail(a->tid, i,
                            "color/env eval rc=%d out_len=%llu err_len=%llu",
                            rc, (unsigned long long)info.out_len,
                            (unsigned long long)info.err_len);
                break;
            }
            const char *tz = getenv("TZ");
            if (tz == NULL || strcmp(tz, "Asia/Tokyo") != 0) {
                thread_fail(a->tid, i, "TZ corrupted: %s", tz ? tz : "(null)");
                break;
            }
        }
    }
    blood_thread_leave();
    return NULL;
}

static void test_tz_env_race_stress(void) {
    if (setenv("TZ", "Asia/Tokyo", 1) != 0 ||
        setenv("JQ_COLORS", "0;90", 1) != 0) {
        thread_fail(-1, 0, "setenv failed");
        return;
    }
    bj_program_t tz_prog = stress_compile("1731627341 | strftime(\"%z %Z %s\")", "tz");
    bj_program_t env_prog = stress_compile("$ENV.TZ", "env");
    bj_program_t color_prog = stress_compile("empty", "color");
    if (!tz_prog || !env_prog || !color_prog) {
        bj_program_free(tz_prog);
        bj_program_free(env_prog);
        bj_program_free(color_prog);
        return;
    }
    pthread_t th[4];
    struct StressTzArg args[4];
    for (int i = 0; i < 4; i++) {
        args[i].tz_prog = tz_prog;
        args[i].env_prog = env_prog;
        args[i].color_prog = color_prog;
        args[i].tid = i;
        args[i].iters = 1200;
        pthread_create(&th[i], NULL, stress_tz_worker, &args[i]);
    }
    for (int i = 0; i < 4; i++)
        pthread_join(th[i], NULL);
    const char *tz = getenv("TZ");
    if (tz == NULL || strcmp(tz, "Asia/Tokyo") != 0)
        thread_fail(-1, 0, "final TZ corrupted: %s", tz ? tz : "(null)");
    bj_program_free(tz_prog);
    bj_program_free(env_prog);
    bj_program_free(color_prog);
}

struct StressFreeArg {
    bj_program_t prog;
    bj_session_t sess;
    atomic_int stop;
    atomic_int done;
    int tid;
};

static void *stress_free_worker(void *vp) {
    struct StressFreeArg *a = (struct StressFreeArg *)vp;
    if (blood_thread_enter() != 0) {
        thread_fail(a->tid, -1, "stress free enter failed");
        return NULL;
    }
    bj_eval_options opts;
    bj_eval_options_init(&opts);
    opts.flags = BJ_EVAL_COMPACT;
    const uint8_t in[] = "1\n";
    uint8_t out[8], err[32];
    while (!atomic_load_explicit(&a->stop, memory_order_relaxed)) {
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        int rc = bj_program_eval(a->prog, in, sizeof in - 1, &opts, out,
                                 sizeof out, err, sizeof err, &info);
        if (rc == BJ_OK) {
            if (info.out_len != 2 || out[0] != '1' || out[1] != '\n') {
                thread_fail(a->tid, 0, "free-race eval bad output");
                break;
            }
        } else if (rc != BJ_ERR_INVALID_HANDLE) {
            thread_fail(a->tid, 0, "free-race eval rc=%d", rc);
            break;
        }
        int ir = bj_session_info(a->sess, &info);
        if (ir != BJ_OK && ir != BJ_ERR_INVALID_HANDLE && ir != BJ_ERR_BUSY) {
            thread_fail(a->tid, 0, "free-race session_info rc=%d", ir);
            break;
        }
        atomic_fetch_add_explicit(&a->done, 1, memory_order_relaxed);
    }
    blood_thread_leave();
    return NULL;
}

static void test_program_free_race(void) {
    bj_eval_options opts;
    bj_eval_options_init(&opts);
    opts.flags = BJ_EVAL_COMPACT;
    const uint8_t in[] = "1\n";
    for (int round = 0; round < 20; round++) {
        bj_program_t p = stress_compile(".", "free-race");
        if (!p)
            return;
        bj_session_t s = 0;
        if (bj_session_new(p, &opts, &s) != BJ_OK || s == 0) {
            thread_fail(-1, round, "free-race session_new failed");
            bj_program_free(p);
            return;
        }
        pthread_t th[4];
        struct StressFreeArg args[4];
        for (int i = 0; i < 4; i++) {
            args[i].prog = p;
            args[i].sess = s;
            args[i].tid = i;
            atomic_init(&args[i].stop, 0);
            atomic_init(&args[i].done, 0);
            pthread_create(&th[i], NULL, stress_free_worker, &args[i]);
        }
        for (int spin = 0; spin < 10000; spin++) {
            int d = 0;
            for (int i = 0; i < 4; i++)
                d += atomic_load_explicit(&args[i].done, memory_order_relaxed);
            if (d >= 32)
                break;
            usleep(100);
        }
        int frc = bj_program_free(p);
        if (frc != BJ_OK)
            thread_fail(-1, round, "program_free race rc=%d", frc);
        for (int i = 0; i < 4; i++)
            atomic_store_explicit(&args[i].stop, 1, memory_order_relaxed);
        for (int i = 0; i < 4; i++)
            pthread_join(th[i], NULL);
        if (bj_program_free(p) != BJ_ERR_INVALID_HANDLE)
            thread_fail(-1, round, "program_free leaked live handle");
        uint8_t out[8], err[8];
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        if (bj_program_eval(p, in, sizeof in - 1, &opts, out, sizeof out,
                            err, sizeof err, &info) != BJ_ERR_INVALID_HANDLE)
            thread_fail(-1, round, "freed program eval did not report invalid");
        if (bj_session_info(s, &info) != BJ_ERR_INVALID_HANDLE)
            thread_fail(-1, round, "session with freed program not invalid");
        if (bj_session_free(s) != BJ_OK)
            thread_fail(-1, round, "session_free after program free failed");
    }
}

struct StressDelayedArg {
    bj_program_t prog;
    bj_session_t sess;
    atomic_int go;
    int mode;
    int rc;
};

static void *stress_delayed_worker(void *vp) {
    struct StressDelayedArg *a = (struct StressDelayedArg *)vp;
    while (!atomic_load_explicit(&a->go, memory_order_acquire)) {
    }
    /* Wait for a sustained session-box claim: short entry claims clear at
       once, while drain/pump holds the box long enough to observe twice. */
    bj_eval_info info;
    int tries = 0;
    while (tries < 100000) {
        if (bj_session_info(a->sess, &info) == BJ_ERR_BUSY) {
            usleep(100);
            if (bj_session_info(a->sess, &info) == BJ_ERR_BUSY)
                break;
        }
        usleep(20);
        tries++;
    }
    if (a->mode == 0)
        a->rc = bj_program_free(a->prog);
    else
        a->rc = bj_session_free(a->sess);
    return NULL;
}

static void test_huge_pull_status(int mode) {
    const char *filter = mode == 0
        ? "\"x\" * 16000000"
        : "\"x\" * 70000, (reduce range(300000) as $i (0; . + 1))";
    bj_program_t p = stress_compile(filter, "huge-pull");
    if (!p)
        return;
    bj_eval_options opts;
    bj_eval_options_init(&opts);
    opts.flags = BJ_EVAL_COMPACT;
    bj_session_t s = 0;
    if (bj_session_new(p, &opts, &s) != BJ_OK || s == 0) {
        thread_fail(-1, mode, "huge-pull session_new failed");
        bj_program_free(p);
        return;
    }
    const uint8_t in[] = "null\n";
    if (bj_session_feed(s, in, sizeof in - 1, 1) != BJ_OK) {
        thread_fail(-1, mode, "huge-pull feed failed");
        bj_session_free(s);
        bj_program_free(p);
        return;
    }
    bj_eval_info info;
    memset(&info, 0xA5, sizeof info);
    if (bj_session_done(s) != 0 || bj_session_info(s, &info) != BJ_OK ||
        info.out_len < 65536u) {
        thread_fail(-1, mode, "huge-pull setup wrong done=%d out=%llu",
                    (int)bj_session_done(s),
                    (unsigned long long)info.out_len);
        bj_session_free(s);
        bj_program_free(p);
        return;
    }
    size_t pending = (size_t)info.out_len;
    size_t cap = pending + 4096;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (buf == NULL) {
        thread_fail(-1, mode, "huge-pull malloc failed");
        bj_session_free(s);
        bj_program_free(p);
        return;
    }
    struct StressDelayedArg d;
    d.prog = p;
    d.sess = s;
    d.mode = mode;
    d.rc = -1;
    atomic_init(&d.go, 0);
    pthread_t th;
    pthread_create(&th, NULL, stress_delayed_worker, &d);
    atomic_store_explicit(&d.go, 1, memory_order_release);
    int64_t n = bj_session_pull_out(s, buf, cap);
    pthread_join(th, NULL);
    if (mode == 0) {
        if (d.rc != BJ_OK)
            thread_fail(-1, mode, "delayed program_free rc=%d", d.rc);
        if (n != (int64_t)pending || buf[0] != '"' ||
            buf[pending - 1] != '\n')
            thread_fail(-1, mode, "pull lost drained bytes n=%lld want=%zu",
                        (long long)n, pending);
        uint8_t tmp[8];
        if (bj_session_pull_out(s, tmp, sizeof tmp) !=
            -(int64_t)BJ_ERR_INVALID_HANDLE)
            thread_fail(-1, mode, "next pull did not report invalid");
        if (bj_session_free(s) != BJ_OK)
            thread_fail(-1, mode, "session_free failed after program free");
        if (bj_program_free(p) != BJ_ERR_INVALID_HANDLE)
            thread_fail(-1, mode, "program handle not retired");
    } else {
        if (d.rc != BJ_ERR_BUSY)
            thread_fail(-1, mode, "session_free while locked rc=%d", d.rc);
        bj_eval_info fin;
        memset(&fin, 0xA5, sizeof fin);
        if (bj_session_info(s, &fin) != BJ_OK)
            thread_fail(-1, mode, "session_info after pull failed");
        if (n != (int64_t)fin.out_len || buf[pending - 1] != '\n' ||
            n <= (int64_t)pending)
            thread_fail(-1, mode, "pull with busy free n=%lld want=%llu",
                        (long long)n, (unsigned long long)fin.out_len);
        if (bj_session_done(s) != 1)
            thread_fail(-1, mode, "session not done after resumed pull");
        if (bj_session_free(s) != BJ_OK)
            thread_fail(-1, mode, "session_free after busy failed");
        if (bj_program_free(p) != BJ_OK)
            thread_fail(-1, mode, "program_free failed after session free");
    }
    free(buf);
}

static void run_extra_stress(void) {
    test_tz_env_race_stress();
    test_program_free_race();
    test_huge_pull_status(0);
    test_huge_pull_status(1);
}
