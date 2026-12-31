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
                         const bj_eval_options *opts,
                         const void *want_out, size_t want_out_len) {
    int rc = eval_once(prog, in, in_len, opts);
    if (rc != BJ_OK)
        fail_msg(file, line, "eval status=%d, want BJ_OK", rc);
    check_bytes(file, line, "out", eval_out, (size_t)eval_info.out_len,
                want_out, want_out_len);
    check_bytes(file, line, "err", eval_err, (size_t)eval_info.err_len, "", 0);
    check_info_zero_flags(file, line, 0);
}

#define EXPECT_OK_RAW(prog, in_ptr, in_len, opts, out_ptr, out_len)            \
    expect_ok_at(__FILE__, __LINE__, (prog), (in_ptr), (in_len), (opts),       \
                 (out_ptr), (out_len))
#define EXPECT_OK(prog, in_cstr, opts, out_cstr)                               \
    expect_ok_at(__FILE__, __LINE__, (prog), (in_cstr), strlen(in_cstr),       \
                 (opts), (out_cstr), strlen(out_cstr))

static int compile_raw(const void *filter, size_t filter_len,
                       const void *filename, size_t filename_len,
                       const void *config, size_t config_len,
                       bj_program_t *out_prog, uint8_t *err, size_t err_cap,
                       uint64_t *err_len) {
    return bj_program_compile((const uint8_t *)filter, filter_len,
                              (const uint8_t *)filename, filename_len,
                              (const uint8_t *)config, config_len,
                              out_prog, err, err_cap, err_len);
}

static bj_program_t compile_ok_at(const char *file, int line,
                                  const char *filter, const char *config) {
    bj_program_t prog = 0;
    uint8_t err[4096];
    uint64_t elen = 0;
    int rc = compile_raw(filter, strlen(filter), NULL, 0,
                         config, config ? strlen(config) : 0, &prog,
                         err, sizeof err, &elen);
    if (rc != BJ_OK) {
        fail_msg(file, line, "compile(%s) status=%d err=%.*s", filter, rc,
                 (int)(elen < sizeof err ? elen : sizeof err), err);
        return 0;
    }
    if (elen != 0)
        fail_msg(file, line, "compile(%s) unexpected err_len=%" PRIu64,
                 filter, elen);
    if (prog == 0)
        fail_msg(file, line, "compile(%s) returned null handle", filter);
    return prog;
}

#define COMPILE_OK(filter, config)                                             \
    compile_ok_at(__FILE__, __LINE__, (filter), (config))

static bj_eval_options opts_with_flags(uint32_t flags) {
    bj_eval_options o;
    memset(&o, 0xA5, sizeof o);
    int rc = bj_eval_options_init(&o);
    CHECK_INT(rc, BJ_OK);
    o.flags = flags;
    return o;
}

static bj_eval_options opts_with_flags_indent(uint32_t flags, int32_t indent) {
    bj_eval_options o = opts_with_flags(flags);
    o.indent = indent;
    return o;
}

/* ----------------------------------------------------------------------- */
/* Small growable byte buffer for session drains                           */
/* ----------------------------------------------------------------------- */

typedef struct {
    uint8_t *data;
    size_t len;
    size_t cap;
} Buf;

static void buf_init(Buf *b) {
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void buf_free(Buf *b) {
    free(b->data);
    b->data = NULL;
    b->len = 0;
    b->cap = 0;
}

static void buf_push(Buf *b, const void *data, size_t n) {
    if (n == 0)
        return;
    if (b->len + n > b->cap) {
        size_t cap = b->cap ? b->cap : 256;
        while (cap < b->len + n)
            cap *= 2;
        uint8_t *p = (uint8_t *)realloc(b->data, cap);
        if (!p) {
            fprintf(stderr, "libbj_test: out of memory\n");
            exit(2);
        }
        b->data = p;
        b->cap = cap;
    }
    memcpy(b->data + b->len, data, n);
    b->len += n;
}

/* Drains stdout/stderr until pull returns 0 or an error. Returns the
 * negative API error (or 0 on a clean drain). */
static int64_t drain_out(bj_session_t s, Buf *out, uint8_t *tmp, size_t cap) {
    for (;;) {
        int64_t n = bj_session_pull_out(s, tmp, cap);
        if (n < 0)
            return n;
        if (n == 0)
            return 0;
        buf_push(out, tmp, (size_t)n);
    }
}

static int64_t drain_err(bj_session_t s, Buf *err, uint8_t *tmp, size_t cap) {
    for (;;) {
        int64_t n = bj_session_pull_err(s, tmp, cap);
        if (n < 0)
            return n;
        if (n == 0)
            return 0;
        buf_push(err, tmp, (size_t)n);
    }
}

/* ----------------------------------------------------------------------- */
/* 1. ABI version, options init and validation                             */
/* ----------------------------------------------------------------------- */

static void test_abi_and_options(void) {
    CHECK_INT(bj_abi_version(), BJ_ABI_VERSION);
    CHECK_INT(bj_abi_version(), 1);
    CHECK_INT(BJ_EVAL_OPTIONS_SIZE, 16);
    CHECK_INT(BJ_EVAL_INFO_SIZE, 32);

    bj_eval_options o;
    memset(&o, 0xA5, sizeof o);
    CHECK_INT(bj_eval_options_init(&o), BJ_OK);
    CHECK_INT(o.struct_size, 16);
    CHECK_INT(o.flags, 0);
    CHECK_INT(o.indent, 2);
    CHECK_INT(o.reserved, 0);

    bj_program_t prog = COMPILE_OK(".", NULL);

    const char *invalid_options_err = "libbj: invalid options\n";

    /* struct_size 0 is rejected at eval and session_new. */
    bj_eval_options bad = opts_with_flags(0);
    bad.struct_size = 0;
    memset(&eval_info, 0x5A, sizeof eval_info);
    int rc = bj_program_eval(prog, (const uint8_t *)"1\n", 2, &bad, NULL, 0,
                             NULL, 0, &eval_info);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
    CHECK_INT(eval_info.out_len, 0);
    CHECK_INT(eval_info.err_len, strlen(invalid_options_err));
    CHECK_INT(eval_info.exit_code, 0);
    CHECK_INT(eval_info.halted, 0);
    CHECK_INT(eval_info.had_runtime_error, 0);
    CHECK_INT(eval_info.had_parse_error, 0);
    CHECK_INT(eval_info.had_output_error, 0);
    CHECK_INT(eval_info.reserved, 0);
    bj_session_t s = 123;
    rc = bj_session_new(prog, &bad, &s);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
    CHECK(s == 0);

    /* Unknown flag bit (including the upper 16 reserved bits). */
    bj_eval_options bad_flag = opts_with_flags(1u << 16);
    rc = bj_program_eval(prog, (const uint8_t *)"1\n", 2, &bad_flag, NULL, 0,
                         NULL, 0, &eval_info);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
    s = 77;
    CHECK_INT(bj_session_new(prog, &bad_flag, &s), BJ_ERR_INVALID_ARGUMENT);
    CHECK(s == 0);
    bad_flag.flags = 1u << 31;
    rc = bj_program_eval(prog, (const uint8_t *)"1\n", 2, &bad_flag, NULL, 0,
                         NULL, 0, &eval_info);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);

    /* Pretty indent 8 and negative indent are invalid. */
    bj_eval_options bad_indent = opts_with_flags_indent(0, 8);
    rc = bj_program_eval(prog, (const uint8_t *)"1\n", 2, &bad_indent, NULL, 0,
                         NULL, 0, &eval_info);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
    s = 88;
    CHECK_INT(bj_session_new(prog, &bad_indent, &s), BJ_ERR_INVALID_ARGUMENT);
    CHECK(s == 0);
    bad_indent = opts_with_flags_indent(0, -1);
    CHECK_INT(bj_program_eval(prog, (const uint8_t *)"1\n", 2, &bad_indent,
                              NULL, 0, NULL, 0, &eval_info),
              BJ_ERR_INVALID_ARGUMENT);

    /* Compact/tab options ignore indent range. */
    bj_eval_options compact8 = opts_with_flags_indent(BJ_EVAL_COMPACT, 8);
    EXPECT_OK(prog, "1\n", &compact8, "1\n");
    bj_eval_options tabneg = opts_with_flags_indent(BJ_EVAL_TAB, -3);
    EXPECT_OK(prog, "1\n", &tabneg, "1\n");

    /* Invalid options with a real error buffer copy the API diagnostic. */
    uint8_t errbuf[64];
    memset(errbuf, 0xEE, sizeof errbuf);
    memset(&eval_info, 0x5A, sizeof eval_info);
    rc = bj_program_eval(prog, (const uint8_t *)"1\n", 2, &bad, NULL, 0,
                         errbuf, sizeof errbuf, &eval_info);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
    CHECK_INT(eval_info.err_len, strlen(invalid_options_err));
    check_bytes(__FILE__, __LINE__, "invalid opts err", errbuf,
                (size_t)eval_info.err_len, invalid_options_err,
                strlen(invalid_options_err));

    CHECK_INT(bj_program_free(prog), BJ_OK);
    CHECK_INT(bj_program_free(prog), BJ_ERR_INVALID_HANDLE);
    CHECK_INT(bj_program_free(0), BJ_ERR_INVALID_HANDLE);
}

/* ----------------------------------------------------------------------- */
/* 2. Compile/eval basics and output modes                                 */
/* ----------------------------------------------------------------------- */

static void test_basics(void) {
    bj_program_t mapid = COMPILE_OK("map(.id)", NULL);
    bj_eval_options pretty = opts_with_flags(0);
    bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);
    bj_eval_options indent4 = opts_with_flags_indent(0, 4);
    bj_eval_options tab = opts_with_flags(BJ_EVAL_TAB);

    EXPECT_OK(mapid, "[{\"id\":1},{\"id\":2}]\n", &pretty,
              "[\n  1,\n  2\n]\n");
    EXPECT_OK(mapid, "[{\"id\":1},{\"id\":2}]\n", &compact, "[1,2]\n");
    EXPECT_OK(mapid, "[{\"id\":1},{\"id\":2}]\n", &indent4,
              "[\n    1,\n    2\n]\n");
    EXPECT_OK(mapid, "[{\"id\":1},{\"id\":2}]\n", &tab,
              "[\n\t1,\n\t2\n]\n");
    CHECK_INT(bj_program_free(mapid), BJ_OK);

    bj_program_t dot = COMPILE_OK(".", NULL);
    EXPECT_OK(dot, "{\"b\":1,\"a\":[true,null,\"x\"]}\n", &pretty,
              "{\n  \"b\": 1,\n  \"a\": [\n    true,\n    null,\n    \"x\"\n  ]\n}\n");
    EXPECT_OK(dot, "{\"b\":1,\"a\":[true,null,\"x\"]}\n", &compact,
              "{\"b\":1,\"a\":[true,null,\"x\"]}\n");

    bj_eval_options compact_sort = opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_SORT_KEYS);
    EXPECT_OK(dot, "{\"b\":1,\"a\":[true,null,\"x\"]}\n", &compact_sort,
              "{\"a\":[true,null,\"x\"],\"b\":1}\n");

    /* ASCII escaping changes only non-ASCII characters. */
    bj_eval_options compact_ascii = opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_ASCII);
    EXPECT_OK(dot, "\"\\u00e9\"\n", &compact, "\"\xc3\xa9\"\n");
    EXPECT_OK(dot, "\"\\u00e9\"\n", &compact_ascii, "\"\\u00e9\"\n");
    EXPECT_OK(dot, "\"\\u263a\"\n", &compact_ascii, "\"\\u263a\"\n");

    /* Raw output strings/numbers, including empty string. */
    bj_eval_options raw = opts_with_flags(BJ_EVAL_RAW);
    EXPECT_OK(dot, "\"hi\"\n", &raw, "hi\n");
    EXPECT_OK(dot, "42\n", &raw, "42\n");
    EXPECT_OK(dot, "null\n", &raw, "null\n");
    EXPECT_OK(dot, "\"\"\n", &raw, "\n");

    /* Join output (no trailing newline). */
    bj_program_t iter = COMPILE_OK(".[]", NULL);
    bj_eval_options join = opts_with_flags(BJ_EVAL_JOIN);
    EXPECT_OK(iter, "[\"a\",\"b\"]\n", &join, "ab");

    /* --raw-output0 emits NUL after each string. */
    bj_eval_options raw0 = opts_with_flags(BJ_EVAL_RAW0);
    const uint8_t raw0_expect[] = {'a', 0, 'b', 0};
    EXPECT_OK_RAW(iter, "[\"a\",\"b\"]\n", strlen("[\"a\",\"b\"]\n"), &raw0,
                  raw0_expect, sizeof raw0_expect);

    /* NUL in a string is an output error; error on last document gives exit 5. */
    {
        const char *nul_in = "\"a\"\n\"\\u0000\"\n";
        int rc = eval_once(dot, nul_in, strlen(nul_in), &raw0);
        CHECK_INT(rc, BJ_OK);
        const uint8_t want_out[] = {'a', 0};
        CHECK_OUT(want_out, sizeof want_out);
        CHECK_ERR_STR("jq: error (at <stdin>:2): Cannot dump a string containing NUL with --raw-output0 option\n");
        CHECK_INT(eval_info.exit_code, 5);
        CHECK_INT(eval_info.had_output_error, 1);
        CHECK_INT(eval_info.had_runtime_error, 0);
        CHECK_INT(eval_info.had_parse_error, 0);
        CHECK_INT(eval_info.halted, 0);
        CHECK_INT(eval_info.out_len, 2);

        /* A successful later document replaces ret, so exit becomes 0. */
        const char *nul_mid = "\"a\"\n\"\\u0000\"\n\"b\"\n";
        rc = eval_once(dot, nul_mid, strlen(nul_mid), &raw0);
        CHECK_INT(rc, BJ_OK);
        const uint8_t want_out_mid[] = {'a', 0, 'b', 0};
        CHECK_OUT(want_out_mid, sizeof want_out_mid);
        CHECK_ERR_STR("jq: error (at <stdin>:2): Cannot dump a string containing NUL with --raw-output0 option\n");
        CHECK_INT(eval_info.had_output_error, 1);
        CHECK_INT(eval_info.exit_code, 0);
    }

    /* Numeric literal preservation (decNumber formatting). */
    EXPECT_OK(dot, "1E123\n", &compact, "1E+123\n");
    EXPECT_OK(dot, "100000000000000000000\n", &compact,
              "100000000000000000000\n");
    EXPECT_OK(dot, "0.1000000000000000000000000001\n", &compact,
              "0.1000000000000000000000000001\n");

    /* null/booleans/objects. */
    EXPECT_OK(dot, "null\n", &compact, "null\n");
    EXPECT_OK(dot, "true\n", &compact, "true\n");
    EXPECT_OK(dot, "false\n", &compact, "false\n");

    /* --seq prefixes each JSON result with 0x1e. */
    {
        bj_eval_options seq = opts_with_flags(BJ_EVAL_SEQ);
        const uint8_t seq_in[] = {0x1e, '1', '\n', 0x1e, '2', '\n'};
        const uint8_t seq_want[] = {0x1e, '1', '\n', 0x1e, '2', '\n'};
        EXPECT_OK_RAW(dot, seq_in, sizeof seq_in, &seq, seq_want, sizeof seq_want);
    }

    /* Color output with the default palette (clear JQ_COLORS first). */
    {
        (void)unsetenv("JQ_COLORS");
        bj_eval_options color = opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_COLOR);
        const char color_want[] =
            "\x1b[1;39m{" "\x1b[0m"
            "\x1b[1;34m\"a\"" "\x1b[0m"
            "\x1b[1;39m:" "\x1b[0m"
            "\x1b[0;39m1" "\x1b[0m"
            "\x1b[1;39m}" "\x1b[0m\n";
        EXPECT_OK_RAW(dot, "{\"a\":1}\n", strlen("{\"a\":1}\n"), &color,
                      color_want, sizeof color_want - 1);
        bj_eval_options nocolor =
            opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_COLOR | BJ_EVAL_NO_COLOR);
        EXPECT_OK(dot, "{\"a\":1}\n", &nocolor, "{\"a\":1}\n");
    }

    CHECK_INT(bj_program_free(dot), BJ_OK);
    CHECK_INT(bj_program_free(iter), BJ_OK);
}

/* ----------------------------------------------------------------------- */
/* 3. Compile config, compile errors and buffer protocol                   */
/* ----------------------------------------------------------------------- */

static void test_compile_config_and_errors(void) {
    /* Named args, positional args, $ARGS and $JQ_BUILD_CONFIGURATION. */
    {
        const char *cfg =
            "{\"args\":{\"x\":\"hello\",\"n\":42,\"obj\":{\"a\":[1,2]}},"
            "\"positional\":[\"p1\",2,true]}";
        const char *filter =
            "[$x, $n, $obj.a, $ARGS.named.x, $ARGS.named.n, $ARGS.positional, "
            "($JQ_BUILD_CONFIGURATION | type)]";
        bj_program_t p = COMPILE_OK(filter, cfg);
        bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);
        EXPECT_OK(p, "null\n", &compact,
                  "[\"hello\",42,[1,2],\"hello\",42,[\"p1\",2,true],\"string\"]\n");
        CHECK_INT(bj_program_free(p), BJ_OK);
    }

    /* Simple numeric named args: $x + $y. */
    {
        bj_program_t p = COMPILE_OK("$x + $y", "{\"args\":{\"x\":2,\"y\":3}}");
        bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);
        EXPECT_OK(p, "null\n", &compact, "5\n");
        CHECK_INT(bj_program_free(p), BJ_OK);
    }

    /* User args named ARGS / JQ_BUILD_CONFIGURATION are injected as expected. */
    {
        const char *cfg =
            "{\"args\":{\"ARGS\":\"ignored\",\"JQ_BUILD_CONFIGURATION\":\"custom\"}}";
        const char *filter = "[ $ARGS, $JQ_BUILD_CONFIGURATION, $ARGS.named.ARGS ]";
        bj_program_t p = COMPILE_OK(filter, cfg);
        bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);
        EXPECT_OK(p, "null\n", &compact,
                  "[{\"positional\":[],\"named\":{\"ARGS\":\"ignored\",\"JQ_BUILD_CONFIGURATION\":\"custom\"}},\"custom\",\"ignored\"]\n");
        CHECK_INT(bj_program_free(p), BJ_OK);
    }

    /* library_paths, jq_origin and prog_origin are honored. */
    {
        char tmpl[] = "/tmp/libbj-test-XXXXXX";
        char *dir = mkdtemp(tmpl);
        CHECK(dir != NULL);
        if (dir) {
            char modpath[512];
            snprintf(modpath, sizeof modpath, "%s/m.jq", dir);
            FILE *f = fopen(modpath, "wb");
            CHECK(f != NULL);
            if (f) {
                const char *src = "def f: 42;\n";
                CHECK(fwrite(src, 1, strlen(src), f) == strlen(src));
                CHECK(fclose(f) == 0);
            }
            char cfg[768];
            snprintf(cfg, sizeof cfg,
                     "{\"library_paths\":[\"%s\"],\"jq_origin\":\"/jq\","
                     "\"prog_origin\":\"/prog\"}",
                     dir);
            bj_program_t p = COMPILE_OK(
                "import \"m\" as m; [m::f, (get_search_list | length), "
                "get_prog_origin, get_jq_origin]",
                cfg);
            bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);
            EXPECT_OK(p, "null\n", &compact, "[42,1,\"/prog\",\"/jq\"]\n");
            CHECK_INT(bj_program_free(p), BJ_OK);
            (void)unlink(modpath);
            (void)rmdir(dir);
        }
    }

    /* Exact compile error text and buffer protocol. */
    {
        const char *err_if =
            "jq: error: syntax error, unexpected end of file at <top-level>, line 1, column 11:\n"
            "    if . then 1\n"
            "              ^\n"
            "jq: error: Possibly unterminated 'if' statement at <top-level>, line 1, column 1:\n"
            "    if . then 1\n"
            "    ^^^^^^^^^^^\n"
            "jq: 2 compile errors\n";
        const char *err_plus =
            "jq: error: syntax error, unexpected end of file at <top-level>, line 1, column 3:\n"
            "    1 +\n"
            "      ^\n"
            "jq: 1 compile error\n";
        const char *filter_if = "if . then 1";
        const char *filter_plus = "1 +";

        bj_program_t prog = 12345;
        uint64_t elen = 999;
        uint8_t full[4096];
        memset(full, 0, sizeof full);
        int rc = compile_raw(filter_if, strlen(filter_if), NULL, 0, NULL, 0,
                             &prog, full, sizeof full, &elen);
        CHECK_INT(rc, BJ_ERR_COMPILE);
        CHECK(prog == 0);
        CHECK_INT(elen, strlen(err_if));
        check_bytes(__FILE__, __LINE__, "compile err", full, (size_t)elen,
                    err_if, strlen(err_if));

        prog = 12345;
        elen = 999;
        rc = compile_raw(filter_plus, strlen(filter_plus), NULL, 0, NULL, 0,
                         &prog, full, sizeof full, &elen);
        CHECK_INT(rc, BJ_ERR_COMPILE);
        CHECK(prog == 0);
        CHECK_INT(elen, strlen(err_plus));
        check_bytes(__FILE__, __LINE__, "compile err", full, (size_t)elen,
                    err_plus, strlen(err_plus));

        /* Size query with (NULL, 0): returns primary status and full length. */
        prog = 54321;
        elen = 1;
        rc = compile_raw(filter_if, strlen(filter_if), NULL, 0, NULL, 0,
                         &prog, NULL, 0, &elen);
        CHECK_INT(rc, BJ_ERR_COMPILE);
        CHECK(prog == 0);
        CHECK_INT(elen, strlen(err_if));

        /* Truncated buffer: copies prefix, no overflow, full err_len. */
        uint8_t small[24];
        memset(small, 0xEE, sizeof small);
        prog = 54321;
        rc = compile_raw(filter_if, strlen(filter_if), NULL, 0, NULL, 0,
                         &prog, small, 8, &elen);
        CHECK_INT(rc, BJ_ERR_COMPILE);
        CHECK(prog == 0);
        CHECK_INT(elen, strlen(err_if));
        check_bytes(__FILE__, __LINE__, "compile truncated", small, 8,
                    err_if, 8);
        for (size_t i = 8; i < sizeof small; i++)
            CHECK_INT(small[i], 0xEE);

        /* Retry with exact buffer gets the whole message. */
        uint8_t *exact = (uint8_t *)malloc((size_t)elen);
        CHECK(exact != NULL);
        if (exact) {
            prog = 54321;
            uint64_t elen2 = 0;
            rc = compile_raw(filter_if, strlen(filter_if), NULL, 0, NULL, 0,
                             &prog, exact, (size_t)elen, &elen2);
            CHECK_INT(rc, BJ_ERR_COMPILE);
            CHECK(prog == 0);
            CHECK_INT(elen2, elen);
            check_bytes(__FILE__, __LINE__, "compile exact", exact,
                        (size_t)elen2, err_if, strlen(err_if));
            free(exact);
        }

        /* Filename is reported in compile errors. */
        const char *fname = "prog.jq";
        memset(full, 0, sizeof full);
        prog = 1;
        elen = 0;
        rc = compile_raw(filter_if, strlen(filter_if), fname, strlen(fname),
                         NULL, 0, &prog, full, sizeof full, &elen);
        CHECK_INT(rc, BJ_ERR_COMPILE);
        CHECK(prog == 0);
        const char *needle = "prog.jq";
        int found = 0;
        for (size_t i = 0; i + strlen(needle) <= (size_t)elen; i++) {
            if (memcmp(full + i, needle, strlen(needle)) == 0) {
                found = 1;
                break;
            }
        }
        CHECK(found);
        CHECK(elen > 0 && full[0] == 'j' && full[elen - 1] == '\n');
    }

    /* Invalid config JSON. */
    {
        uint8_t err[512];
        uint64_t elen = 0;
        bj_program_t prog = 99;
        int rc = compile_raw(".", 1, NULL, 0, "{", 1, &prog, err, sizeof err,
                             &elen);
        CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
        CHECK(prog == 0);
        const char *want =
            "libbj: invalid compile config: Unfinished JSON term at EOF at line 1, column 1\n";
        CHECK_INT(elen, strlen(want));
        check_bytes(__FILE__, __LINE__, "invalid config err", err, (size_t)elen,
                    want, strlen(want));

        prog = 99;
        rc = compile_raw(".", 1, NULL, 0, "[]", 2, &prog, err, sizeof err, &elen);
        CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
        CHECK(prog == 0);
        const char *want2 = "libbj: invalid compile config: expected object\n";
        CHECK_INT(elen, strlen(want2));
        check_bytes(__FILE__, __LINE__, "invalid config err", err, (size_t)elen,
                    want2, strlen(want2));

        prog = 99;
        const char *cfg_bogus = "{\"bogus\":1}";
        rc = compile_raw(".", 1, NULL, 0, cfg_bogus, strlen(cfg_bogus), &prog,
                         err, sizeof err, &elen);
        CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
        CHECK(prog == 0);
        const char *want3 = "libbj: invalid compile config: unknown key: bogus\n";
        CHECK_INT(elen, strlen(want3));
        check_bytes(__FILE__, __LINE__, "invalid config err", err, (size_t)elen,
                    want3, strlen(want3));

        /* Size query for config error with (NULL, 0). */
        prog = 99;
        elen = 0;
        rc = compile_raw(".", 1, NULL, 0, "{", 1, &prog, NULL, 0, &elen);
        CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
        CHECK(prog == 0);
        CHECK_INT(elen, strlen(want));
    }

    /* NUL byte in filter is rejected before compilation. */
    {
        const uint8_t filt[] = {'1', 0, '+', '1'};
        const char *want = "jq: program file contains NUL bytes\n";
        bj_program_t prog = 99;
        uint8_t err[128];
        uint64_t elen = 0;
        int rc = compile_raw(filt, sizeof filt, NULL, 0, NULL, 0, &prog, err,
                             sizeof err, &elen);
        CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
        CHECK(prog == 0);
        CHECK_INT(elen, strlen(want));
        check_bytes(__FILE__, __LINE__, "nul filter err", err, (size_t)elen,
                    want, strlen(want));

        prog = 99;
        elen = 0;
        rc = compile_raw(filt, sizeof filt, NULL, 0, NULL, 0, &prog, NULL, 0,
                         &elen);
        CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
        CHECK(prog == 0);
        CHECK_INT(elen, strlen(want));
    }

    /* Compile with NULL empty config/filename is accepted. */
    {
        bj_program_t p = 0;
        uint64_t elen = 99;
        int rc = compile_raw(".", 1, NULL, 0, NULL, 0, &p, NULL, 0, &elen);
        CHECK_INT(rc, BJ_OK);
        CHECK(p != 0);
        CHECK_INT(elen, 0);
        CHECK_INT(bj_program_free(p), BJ_OK);
    }
}

/* ----------------------------------------------------------------------- */
/* 4. One-shot eval buffer protocol and empty inputs                       */
/* ----------------------------------------------------------------------- */

static void test_eval_buffer_protocol(void) {
    bj_program_t dot = COMPILE_OK(".", NULL);
    bj_eval_options pretty = opts_with_flags(0);
    bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);

    /* Size query with (NULL, 0) output and error buffers. */
    bj_eval_info info;
    memset(&info, 0xA5, sizeof info);
    const uint8_t one[] = "1\n";
    int rc = bj_program_eval(dot, one, 2, &pretty, NULL, 0, NULL, 0, &info);
    CHECK_INT(rc, BJ_ERR_BUFFER_TOO_SMALL);
    CHECK_INT(info.out_len, 2);
    CHECK_INT(info.err_len, 0);
    CHECK_INT(info.exit_code, 0);
    CHECK_INT(info.halted, 0);
    CHECK_INT(info.had_runtime_error, 0);
    CHECK_INT(info.had_parse_error, 0);
    CHECK_INT(info.had_output_error, 0);
    CHECK_INT(info.reserved, 0);

    /* Retry with exact buffer; sentinel beyond out_len untouched. */
    uint8_t out[4];
    memset(out, 0xCC, sizeof out);
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(dot, one, 2, &pretty, out, 2, NULL, 0, &info);
    CHECK_INT(rc, BJ_OK);
    CHECK_INT(info.out_len, 2);
    CHECK_INT(info.err_len, 0);
    check_bytes(__FILE__, __LINE__, "out", out, 2, "1\n", 2);
    CHECK_INT(out[2], 0xCC);
    CHECK_INT(out[3], 0xCC);

    /* Larger buffer also succeeds and leaves the tail untouched. */
    uint8_t big[16];
    memset(big, 0xDD, sizeof big);
    rc = bj_program_eval(dot, one, 2, &pretty, big, sizeof big, NULL, 0, &info);
    CHECK_INT(rc, BJ_OK);
    check_bytes(__FILE__, __LINE__, "out", big, 2, "1\n", 2);
    for (size_t i = 2; i < sizeof big; i++)
        CHECK_INT(big[i], 0xDD);

    /* Empty input stream: success, no output, exit 0; -e gives exit 4. */
    rc = bj_program_eval(dot, NULL, 0, &compact, NULL, 0, NULL, 0, &info);
    CHECK_INT(rc, BJ_OK);
    CHECK_INT(info.out_len, 0);
    CHECK_INT(info.err_len, 0);
    CHECK_INT(info.exit_code, 0);
    bj_eval_options exit_status =
        opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_EXIT_STATUS);
    rc = bj_program_eval(dot, NULL, 0, &exit_status, NULL, 0, NULL, 0, &info);
    CHECK_INT(rc, BJ_OK);
    CHECK_INT(info.out_len, 0);
    CHECK_INT(info.err_len, 0);
    CHECK_INT(info.exit_code, 4);

    /* Invalid handle reports full diagnostic length even with empty buffers. */
    const char *invalid_handle_msg = "libbj: invalid handle\n";
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(0, one, 2, &pretty, NULL, 0, NULL, 0, &info);
    CHECK_INT(rc, BJ_ERR_INVALID_HANDLE);
    CHECK_INT(info.out_len, 0);
    CHECK_INT(info.err_len, strlen(invalid_handle_msg));
    CHECK_INT(info.exit_code, 0);
    uint8_t errbuf[64];
    memset(errbuf, 0xEE, sizeof errbuf);
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(0, one, 2, &pretty, NULL, 0, errbuf, sizeof errbuf,
                         &info);
    CHECK_INT(rc, BJ_ERR_INVALID_HANDLE);
    CHECK_INT(info.err_len, strlen(invalid_handle_msg));
    check_bytes(__FILE__, __LINE__, "invalid handle err", errbuf,
                (size_t)info.err_len, invalid_handle_msg,
                strlen(invalid_handle_msg));

    /* Invalid options: primary status wins over small buffers. */
    bj_eval_options badopts = opts_with_flags(0);
    badopts.struct_size = 0;
    const char *invalid_opts_msg = "libbj: invalid options\n";
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(dot, one, 2, &badopts, NULL, 0, NULL, 0, &info);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
    CHECK_INT(info.out_len, 0);
    CHECK_INT(info.err_len, strlen(invalid_opts_msg));
    memset(errbuf, 0xEE, sizeof errbuf);
    rc = bj_program_eval(dot, one, 2, &badopts, NULL, 0, errbuf, sizeof errbuf,
                         &info);
    CHECK_INT(rc, BJ_ERR_INVALID_ARGUMENT);
    check_bytes(__FILE__, __LINE__, "invalid opts err", errbuf,
                (size_t)info.err_len, invalid_opts_msg,
                strlen(invalid_opts_msg));

    /* Output buffer too small still copies the truncated prefix. */
    bj_program_t iter = COMPILE_OK(".[]", NULL);
    const char *iter_in = "[1,2]\n";
    uint8_t trunc[4];
    memset(trunc, 0xAA, sizeof trunc);
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(iter, (const uint8_t *)iter_in, strlen(iter_in),
                         &compact, trunc, 2, NULL, 0, &info);
    CHECK_INT(rc, BJ_ERR_BUFFER_TOO_SMALL);
    CHECK_INT(info.out_len, 4);
    CHECK_INT(info.err_len, 0);
    check_bytes(__FILE__, __LINE__, "trunc out", trunc, 2, "1\n", 2);
    CHECK_INT(trunc[2], 0xAA);
    CHECK_INT(trunc[3], 0xAA);
    uint8_t full_out[4];
    rc = bj_program_eval(iter, (const uint8_t *)iter_in, strlen(iter_in),
                         &compact, full_out, sizeof full_out, NULL, 0, &info);
    CHECK_INT(rc, BJ_OK);
    CHECK_INT(info.out_len, 4);
    check_bytes(__FILE__, __LINE__, "full out", full_out, 4, "1\n2\n", 4);

    /* Error buffer too small: eval itself succeeded, runtime error reported. */
    bj_program_t errprog = COMPILE_OK("error(\"boom\")", NULL);
    const char *want_err = "jq: error (at <stdin>:1): boom\n";
    uint8_t err_trunc[8];
    memset(err_trunc, 0xBB, sizeof err_trunc);
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(errprog, one, 2, &compact, NULL, 0, err_trunc, 4,
                         &info);
    CHECK_INT(rc, BJ_ERR_BUFFER_TOO_SMALL);
    CHECK_INT(info.out_len, 0);
    CHECK_INT(info.err_len, strlen(want_err));
    CHECK_INT(info.exit_code, 5);
    CHECK_INT(info.had_runtime_error, 1);
    check_bytes(__FILE__, __LINE__, "trunc err", err_trunc, 4, want_err, 4);
    for (size_t i = 4; i < sizeof err_trunc; i++)
        CHECK_INT(err_trunc[i], 0xBB);
    uint8_t full_err[64];
    memset(&info, 0xA5, sizeof info);
    rc = bj_program_eval(errprog, one, 2, &compact, NULL, 0, full_err,
                         sizeof full_err, &info);
    CHECK_INT(rc, BJ_OK);
    CHECK_INT(info.out_len, 0);
    CHECK_INT(info.err_len, strlen(want_err));
    CHECK_INT(info.exit_code, 5);
    CHECK_INT(info.had_runtime_error, 1);
    check_bytes(__FILE__, __LINE__, "full err", full_err, (size_t)info.err_len,
                want_err, strlen(want_err));

    /* Both buffers too small: debug writes stdout and stderr. */
    bj_program_t dbg = COMPILE_OK("debug", NULL);
    memset(&info, 0xA5, sizeof info);
    uint8_t dout[8], derr[16];
    memset(dout, 0x11, sizeof dout);
    memset(derr, 0x22, sizeof derr);
    rc = bj_program_eval(dbg, one, 2, &compact, dout, 1, derr, 4, &info);
    CHECK_INT(rc, BJ_ERR_BUFFER_TOO_SMALL);
    CHECK_INT(info.out_len, 2);
    CHECK_INT(info.err_len, 13);
    CHECK_INT(dout[0], '1');
    CHECK_INT(dout[1], 0x11);
    check_bytes(__FILE__, __LINE__, "trunc debug err", derr, 4,
                "[\"DEBUG:\",1]\n", 4);
    for (size_t i = 4; i < sizeof derr; i++)
        CHECK_INT(derr[i], 0x22);
    rc = bj_program_eval(dbg, one, 2, &compact, dout, sizeof dout, derr,
                         sizeof derr, &info);
    CHECK_INT(rc, BJ_OK);
    check_bytes(__FILE__, __LINE__, "debug out", dout, (size_t)info.out_len,
                "1\n", 2);
    check_bytes(__FILE__, __LINE__, "debug err", derr, (size_t)info.err_len,
                "[\"DEBUG:\",1]\n", 13);

    CHECK_INT(bj_program_free(dot), BJ_OK);
    CHECK_INT(bj_program_free(iter), BJ_OK);
    CHECK_INT(bj_program_free(errprog), BJ_OK);
    CHECK_INT(bj_program_free(dbg), BJ_OK);
}

/* ----------------------------------------------------------------------- */
/* 5. Multi-document input and parse errors                                */
/* ----------------------------------------------------------------------- */

static void test_multidoc_and_parse_errors(void) {
    bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);

    bj_program_t iter = COMPILE_OK(".[]", NULL);
    EXPECT_OK(iter, "[1,2]\n", &compact, "1\n2\n");
    CHECK_INT(bj_program_free(iter), BJ_OK);

    bj_program_t dot = COMPILE_OK(".", NULL);
    EXPECT_OK(dot, "1 2 3", &compact, "1\n2\n3\n");

    const char *bad_in = "1\nbogus\n2\n";
    int rc = eval_once(dot, bad_in, strlen(bad_in), &compact);
    CHECK_INT(rc, BJ_OK);
    CHECK_OUT_STR("1\n");
    const char *want_err =
        "jq: parse error: Invalid numeric literal at line 3, column 0\n";
    CHECK_ERR_STR(want_err);
    CHECK_INT(eval_info.out_len, 2);
    CHECK_INT(eval_info.err_len, strlen(want_err));
    CHECK_INT(eval_info.exit_code, 5);
    CHECK_INT(eval_info.had_parse_error, 1);
    CHECK_INT(eval_info.had_runtime_error, 0);
    CHECK_INT(eval_info.had_output_error, 0);
    CHECK_INT(eval_info.halted, 0);

    /* --seq recovers across records after ignoring a parse error. */
    {
        bj_eval_options seq = opts_with_flags(BJ_EVAL_SEQ);
        const uint8_t seq_in[] = {0x1e, '1', '\n', 0x1e, '@', '\n',
                                  0x1e, '2', '\n'};
        const uint8_t seq_want[] = {0x1e, '1', '\n', 0x1e, '2', '\n'};
        const char *seq_err =
            "jq: ignoring parse error: Invalid numeric literal at line 3, column 0 (need RS to resync)\n";
        rc = eval_once(dot, seq_in, sizeof seq_in, &seq);
        CHECK_INT(rc, BJ_OK);
        CHECK_OUT(seq_want, sizeof seq_want);
        CHECK_ERR_STR(seq_err);
        CHECK_INT(eval_info.exit_code, 0);
        CHECK_INT(eval_info.had_parse_error, 0);
        CHECK_INT(eval_info.had_runtime_error, 0);
        CHECK_INT(eval_info.had_output_error, 0);
    }

    CHECK_INT(bj_program_free(dot), BJ_OK);
}

/* ----------------------------------------------------------------------- */
/* 6. Runtime errors, halt, side effects, and -e exit status               */
/* ----------------------------------------------------------------------- */

static void test_runtime_errors_and_exit_status(void) {
    bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);

    /* Every document fails: both diagnostics are reported, exit 5. */
    bj_program_t boom = COMPILE_OK("error(\"boom\")", NULL);
    {
        const char *in = "1\n2\n";
        int rc = eval_once(boom, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.out_len, 0);
        const char *want =
            "jq: error (at <stdin>:1): boom\n"
            "jq: error (at <stdin>:2): boom\n";
        CHECK_ERR_STR(want);
        CHECK_INT(eval_info.exit_code, 5);
        CHECK_INT(eval_info.had_runtime_error, 1);
        CHECK_INT(eval_info.had_parse_error, 0);
        CHECK_INT(eval_info.had_output_error, 0);
        CHECK_INT(eval_info.halted, 0);
    }
    CHECK_INT(bj_program_free(boom), BJ_OK);

    /* Runtime error stops the document but continues with the next one. */
    bj_program_t cond = COMPILE_OK("if . == 1 then error(\"boom\") else . end", NULL);
    {
        const char *in = "1\n2\n";
        int rc = eval_once(cond, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_OUT_STR("2\n");
        const char *want = "jq: error (at <stdin>:1): boom\n";
        CHECK_ERR_STR(want);
        CHECK_INT(eval_info.exit_code, 0);
        CHECK_INT(eval_info.had_runtime_error, 1);
        CHECK_INT(eval_info.out_len, 2);
        CHECK_INT(eval_info.err_len, strlen(want));
    }
    CHECK_INT(bj_program_free(cond), BJ_OK);

    /* halt and halt_error variants. */
    {
        bj_program_t p = COMPILE_OK("halt", NULL);
        const char *in = "null\n";
        int rc = eval_once(p, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.out_len, 0);
        CHECK_INT(eval_info.err_len, 0);
        CHECK_INT(eval_info.exit_code, 0);
        CHECK_INT(eval_info.halted, 1);
        CHECK_INT(eval_info.had_runtime_error, 0);
        CHECK_INT(bj_program_free(p), BJ_OK);
    }
    {
        bj_program_t p = COMPILE_OK("\"msg\" | halt_error", NULL);
        const char *in = "null\n";
        int rc = eval_once(p, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.out_len, 0);
        CHECK_ERR_STR("msg");
        CHECK_INT(eval_info.exit_code, 5);
        CHECK_INT(eval_info.halted, 1);
        CHECK_INT(bj_program_free(p), BJ_OK);
    }
    {
        bj_program_t p = COMPILE_OK("\"bye\\n\" | halt_error(7)", NULL);
        const char *in = "null\n";
        int rc = eval_once(p, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.out_len, 0);
        CHECK_ERR_STR("bye\n");
        CHECK_INT(eval_info.exit_code, 7);
        CHECK_INT(eval_info.halted, 1);
        CHECK_INT(bj_program_free(p), BJ_OK);
    }
    {
        bj_program_t p = COMPILE_OK("{\"a\":1} | halt_error(9)", NULL);
        const char *in = "null\n";
        int rc = eval_once(p, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.out_len, 0);
        CHECK_ERR_STR("{\"a\":1}\n");
        CHECK_INT(eval_info.exit_code, 9);
        CHECK_INT(eval_info.halted, 1);
        CHECK_INT(eval_info.had_runtime_error, 0);
        CHECK_INT(bj_program_free(p), BJ_OK);
    }

    /* debug/stderr side effects go to stderr bytes, results to stdout. */
    {
        bj_program_t p = COMPILE_OK("debug | . + 1", NULL);
        const char *in = "1\n";
        int rc = eval_once(p, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_OUT_STR("2\n");
        CHECK_ERR_STR("[\"DEBUG:\",1]\n");
        CHECK_INT(eval_info.exit_code, 0);
        CHECK_INT(bj_program_free(p), BJ_OK);
    }
    {
        bj_program_t p = COMPILE_OK("stderr", NULL);
        const char *in1 = "1\n";
        int rc = eval_once(p, in1, strlen(in1), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_OUT_STR("1\n");
        CHECK_ERR_STR("1");
        const char *in2 = "\"x\"\n";
        rc = eval_once(p, in2, strlen(in2), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_OUT_STR("\"x\"\n");
        CHECK_ERR_STR("x");
        CHECK_INT(bj_program_free(p), BJ_OK);
    }

    /* -e / FLAG_EXIT_STATUS rules. */
    {
        bj_program_t dot = COMPILE_OK(".", NULL);
        bj_eval_options eso =
            opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_EXIT_STATUS);
        struct {
            const char *in;
            const char *out;
            int exit_code;
        } cases[] = {
            {"null\n", "null\n", 1},
            {"false\n", "false\n", 1},
            {"true\n", "true\n", 0},
            {"true\nfalse\n", "true\nfalse\n", 1},
            {"false\ntrue\n", "false\ntrue\n", 0},
        };
        for (size_t i = 0; i < sizeof cases / sizeof cases[0]; i++) {
            int rc = eval_once(dot, cases[i].in, strlen(cases[i].in), &eso);
            CHECK_INT(rc, BJ_OK);
            CHECK_OUT_STR(cases[i].out);
            CHECK_INT(eval_info.err_len, 0);
            CHECK_INT(eval_info.exit_code, cases[i].exit_code);
        }
        int rc = eval_once(dot, NULL, 0, &eso);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.out_len, 0);
        CHECK_INT(eval_info.err_len, 0);
        CHECK_INT(eval_info.exit_code, 4);
        CHECK_INT(bj_program_free(dot), BJ_OK);

        bj_program_t empty = COMPILE_OK("empty", NULL);
        const char *in = "1\n";
        rc = eval_once(empty, in, strlen(in), &eso);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.out_len, 0);
        CHECK_INT(eval_info.exit_code, 4);
        rc = eval_once(empty, in, strlen(in), &compact);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(eval_info.exit_code, 0);
        CHECK_INT(bj_program_free(empty), BJ_OK);
    }
}

/* ----------------------------------------------------------------------- */
/* 7. Input modes: slurp, raw, null, long lines, combined flags, stream    */
/* ----------------------------------------------------------------------- */

static void test_input_modes(void) {
    bj_program_t dot = COMPILE_OK(".", NULL);

    /* Slurp JSON. */
    bj_eval_options slurp = opts_with_flags(BJ_EVAL_SLURP | BJ_EVAL_COMPACT);
    EXPECT_OK(dot, "1\n2\n", &slurp, "[1,2]\n");
    bj_eval_options slurp_pretty = opts_with_flags(BJ_EVAL_SLURP);
    EXPECT_OK(dot, "1\n2\n", &slurp_pretty, "[\n  1,\n  2\n]\n");
    EXPECT_OK_RAW(dot, NULL, 0, &slurp, "[]\n", 3);

    /* Raw input and raw output. */
    bj_eval_options raw_in_raw = opts_with_flags(BJ_EVAL_RAW_INPUT | BJ_EVAL_RAW);
    bj_eval_options raw_in_compact =
        opts_with_flags(BJ_EVAL_RAW_INPUT | BJ_EVAL_COMPACT);
    EXPECT_OK_RAW(dot, NULL, 0, &raw_in_raw, "", 0);
    EXPECT_OK(dot, "a\nb\n", &raw_in_raw, "a\nb\n");
    EXPECT_OK(dot, "a\nb", &raw_in_raw, "a\nb\n");
    EXPECT_OK(dot, "a\nb\n", &raw_in_compact, "\"a\"\n\"b\"\n");

    /* CR and NUL bytes are preserved in raw input. */
    {
        const uint8_t in[] = {'a', '\r', '\n', 'b', 0, 'c', '\n'};
        EXPECT_OK_RAW(dot, in, sizeof in, &raw_in_raw, in, sizeof in);
    }
    /* Invalid UTF-8 is sanitized to U+FFFD in raw input strings. */
    {
        const uint8_t in[] = {'a', 0xFF, 'b', '\n'};
        const uint8_t want[] = {'a', 0xEF, 0xBF, 0xBD, 'b', '\n'};
        EXPECT_OK_RAW(dot, in, sizeof in, &raw_in_raw, want, sizeof want);
    }
    /* Raw input long line (across 4091-byte chunk boundary) reassembles. */
    {
        size_t n = 5000;
        char *line = (char *)malloc(n + 1);
        CHECK(line != NULL);
        if (line) {
            memset(line, 'a', n);
            line[n] = '\n';
            bj_program_t lenprog = COMPILE_OK("length", NULL);
            EXPECT_OK_RAW(lenprog, line, n + 1, &raw_in_compact, "5000\n", 5);
            EXPECT_OK_RAW(dot, line, n + 1, &raw_in_raw, line, n + 1);
            CHECK_INT(bj_program_free(lenprog), BJ_OK);
            free(line);
        }
        n = 5002;
        line = (char *)malloc(n + 1);
        CHECK(line != NULL);
        if (line) {
            memset(line, 'b', n);
            line[n] = '\n';
            bj_program_t lenprog = COMPILE_OK("length", NULL);
            char want[32];
            snprintf(want, sizeof want, "%zu\n", n);
            EXPECT_OK_RAW(lenprog, line, n + 1, &raw_in_compact, want,
                          strlen(want));
            CHECK_INT(bj_program_free(lenprog), BJ_OK);
            free(line);
        }
    }

    /* Raw slurp (-Rs). */
    bj_eval_options raw_slurp =
        opts_with_flags(BJ_EVAL_RAW_INPUT | BJ_EVAL_SLURP | BJ_EVAL_COMPACT);
    bj_eval_options raw_slurp_raw =
        opts_with_flags(BJ_EVAL_RAW_INPUT | BJ_EVAL_SLURP | BJ_EVAL_RAW);
    EXPECT_OK(dot, "a\nb", &raw_slurp, "\"a\\nb\"\n");
    EXPECT_OK(dot, "a\nb", &raw_slurp_raw, "a\nb\n");
    EXPECT_OK_RAW(dot, NULL, 0, &raw_slurp, "\"\"\n", 3);
    EXPECT_OK_RAW(dot, NULL, 0, &raw_slurp_raw, "\n", 1);

    /* Null input ignores input bytes entirely. */
    bj_eval_options null_in = opts_with_flags(BJ_EVAL_NULL_INPUT | BJ_EVAL_COMPACT);
    bj_program_t add = COMPILE_OK("1+1", NULL);
    EXPECT_OK(add, "{bad", &null_in, "2\n");
    EXPECT_OK(dot, "{bad", &null_in, "null\n");
    bj_program_t fields = COMPILE_OK("[input_filename, input_line_number]", NULL);
    EXPECT_OK(fields, "{bad", &null_in, "[null,0]\n");
    CHECK_INT(bj_program_free(add), BJ_OK);
    CHECK_INT(bj_program_free(fields), BJ_OK);

    /* Combined -c -S -a. */
    bj_eval_options csa =
        opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_SORT_KEYS | BJ_EVAL_ASCII);
    EXPECT_OK(dot, "{\"b\":\"\\u00e9\",\"a\":1}\n", &csa,
              "{\"a\":1,\"b\":\"\\u00e9\"}\n");

    /* --stream. */
    bj_eval_options stream = opts_with_flags(BJ_EVAL_STREAM | BJ_EVAL_COMPACT);
    EXPECT_OK(dot, "{\"a\":[1,2]}\n", &stream,
              "[[\"a\",0],1]\n[[\"a\",1],2]\n[[\"a\",1]]\n[[\"a\"]]\n");

    CHECK_INT(bj_program_free(dot), BJ_OK);
}

/* ----------------------------------------------------------------------- */
/* 8. Sessions                                                             */
/* ----------------------------------------------------------------------- */

static void test_sessions(void) {
    bj_eval_options compact = opts_with_flags(BJ_EVAL_COMPACT);

    /* Incremental byte-at-a-time feed, pulls before EOF, info, compare. */
    {
        bj_program_t prog = COMPILE_OK(".[]", NULL);
        bj_session_t s = 0;
        CHECK_INT(bj_session_new(prog, &compact, &s), BJ_OK);
        CHECK(s != 0);
        CHECK_INT(bj_session_status(s), BJ_OK);
        CHECK_INT(bj_session_done(s), 0);
        CHECK_INT(bj_session_exit_code(s), 0);

        const char *src = "[1,2]\n{\"a\":3}\n";
        size_t src_len = strlen(src);
        Buf out, err;
        buf_init(&out);
        buf_init(&err);
        uint8_t tmp[64];
        for (size_t i = 0; i < src_len; i++) {
            CHECK_INT(bj_session_feed(s, (const uint8_t *)src + i, 1, 0),
                      BJ_OK);
            CHECK_INT(drain_out(s, &out, tmp, sizeof tmp), 0);
            CHECK_INT(drain_err(s, &err, tmp, sizeof tmp), 0);
            if (i == 5) { /* complete first document before EOF */
                check_bytes(__FILE__, __LINE__, "early session out",
                            out.data, out.len, "1\n2\n", 4);
                CHECK_INT(bj_session_done(s), 0);
            }
        }
        check_bytes(__FILE__, __LINE__, "session out", out.data, out.len,
                    "1\n2\n3\n", 6);
        CHECK_INT(err.len, 0);
        CHECK_INT(bj_session_done(s), 0);

        CHECK_INT(bj_session_feed(s, NULL, 0, 1), BJ_OK);
        CHECK_INT(drain_out(s, &out, tmp, sizeof tmp), 0);
        CHECK_INT(drain_err(s, &err, tmp, sizeof tmp), 0);
        CHECK_INT(bj_session_done(s), 1);
        check_bytes(__FILE__, __LINE__, "session final out", out.data, out.len,
                    "1\n2\n3\n", 6);
        CHECK_INT(err.len, 0);
        int64_t n = bj_session_pull_out(s, tmp, sizeof tmp);
        CHECK_INT(n, 0);
        n = bj_session_pull_err(s, tmp, sizeof tmp);
        CHECK_INT(n, 0);

        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_session_info(s, &info), BJ_OK);
        CHECK_INT(info.out_len, 6);
        CHECK_INT(info.err_len, 0);
        CHECK_INT(info.exit_code, 0);
        CHECK_INT(info.halted, 0);
        CHECK_INT(info.had_runtime_error, 0);
        CHECK_INT(info.had_parse_error, 0);
        CHECK_INT(info.had_output_error, 0);
        CHECK_INT(info.reserved, 0);
        CHECK_INT(bj_session_status(s), BJ_OK);
        CHECK_INT(bj_session_exit_code(s), 0);

        /* Compare against one-shot evaluation. */
        int rc = eval_once(prog, src, src_len, &compact);
        CHECK_INT(rc, BJ_OK);
        check_bytes(__FILE__, __LINE__, "session vs one-shot out", out.data,
                    out.len, eval_out, (size_t)eval_info.out_len);
        CHECK_INT(eval_info.out_len, 6);
        CHECK_INT(eval_info.err_len, 0);
        CHECK_INT(eval_info.exit_code, 0);

        buf_free(&out);
        buf_free(&err);
        CHECK_INT(bj_session_free(s), BJ_OK);
        CHECK_INT(bj_session_free(s), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_program_free(prog), BJ_OK);
    }

    /* Null input session: done immediately after new; feed rejected. */
    {
        bj_program_t prog = COMPILE_OK(".", NULL);
        bj_eval_options null_in =
            opts_with_flags(BJ_EVAL_NULL_INPUT | BJ_EVAL_COMPACT);
        bj_session_t s = 0;
        CHECK_INT(bj_session_new(prog, &null_in, &s), BJ_OK);
        CHECK(s != 0);
        CHECK_INT(bj_session_done(s), 1);
        uint8_t tmp[32];
        CHECK_INT(bj_session_pull_out(s, NULL, 0), 0);
        Buf out, err;
        buf_init(&out);
        buf_init(&err);
        CHECK_INT(drain_out(s, &out, tmp, sizeof tmp), 0);
        CHECK_INT(drain_err(s, &err, tmp, sizeof tmp), 0);
        check_bytes(__FILE__, __LINE__, "null session out", out.data, out.len,
                    "null\n", 5);
        CHECK_INT(err.len, 0);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"1\n", 2, 0),
                  BJ_ERR_INVALID_ARGUMENT);
        CHECK_INT(bj_session_feed(s, NULL, 0, 0), BJ_ERR_INVALID_ARGUMENT);
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_session_info(s, &info), BJ_OK);
        CHECK_INT(info.out_len, 5);
        CHECK_INT(info.err_len, 0);
        CHECK_INT(info.exit_code, 0);
        CHECK_INT(info.halted, 0);
        CHECK_INT(info.had_runtime_error, 0);
        CHECK_INT(info.had_parse_error, 0);
        CHECK_INT(info.had_output_error, 0);
        CHECK_INT(info.reserved, 0);
        CHECK_INT(bj_session_status(s), BJ_OK);
        CHECK_INT(bj_session_exit_code(s), 0);
        buf_free(&out);
        buf_free(&err);
        CHECK_INT(bj_session_free(s), BJ_OK);
        CHECK_INT(bj_program_free(prog), BJ_OK);
    }

    /* Session parse error: done, exit 5, stderr, had_parse_error. */
    {
        bj_program_t prog = COMPILE_OK(".", NULL);
        bj_session_t s = 0;
        CHECK_INT(bj_session_new(prog, &compact, &s), BJ_OK);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"bogus\n", 6, 1), BJ_OK);
        CHECK_INT(bj_session_done(s), 1);
        Buf out, err;
        buf_init(&out);
        buf_init(&err);
        uint8_t tmp[32];
        CHECK_INT(drain_out(s, &out, tmp, sizeof tmp), 0);
        CHECK_INT(drain_err(s, &err, tmp, sizeof tmp), 0);
        CHECK_INT(out.len, 0);
        const char *want_err =
            "jq: parse error: Invalid numeric literal at line 2, column 0\n";
        check_bytes(__FILE__, __LINE__, "session parse err", err.data, err.len,
                    want_err, strlen(want_err));
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_session_info(s, &info), BJ_OK);
        CHECK_INT(info.out_len, 0);
        CHECK_INT(info.err_len, strlen(want_err));
        CHECK_INT(info.exit_code, 5);
        CHECK_INT(info.had_parse_error, 1);
        CHECK_INT(info.had_runtime_error, 0);
        CHECK_INT(info.had_output_error, 0);
        CHECK_INT(info.halted, 0);
        CHECK_INT(bj_session_status(s), BJ_OK);
        CHECK_INT(bj_session_exit_code(s), 5);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"1\n", 2, 0),
                  BJ_ERR_INVALID_ARGUMENT);
        CHECK_INT(bj_session_pull_out(s, tmp, sizeof tmp), 0);
        CHECK_INT(bj_session_pull_err(s, tmp, sizeof tmp), 0);
        buf_free(&out);
        buf_free(&err);
        CHECK_INT(bj_session_free(s), BJ_OK);
        CHECK_INT(bj_program_free(prog), BJ_OK);
    }

    /* Session runtime error continues with the next document. */
    {
        bj_program_t prog =
            COMPILE_OK("if . == 1 then error(\"boom\") else . end", NULL);
        bj_session_t s = 0;
        CHECK_INT(bj_session_new(prog, &compact, &s), BJ_OK);
        const char *in = "1\n2\n";
        CHECK_INT(bj_session_feed(s, (const uint8_t *)in, strlen(in), 1),
                  BJ_OK);
        CHECK_INT(bj_session_done(s), 1);
        Buf out, err;
        buf_init(&out);
        buf_init(&err);
        uint8_t tmp[64];
        CHECK_INT(drain_out(s, &out, tmp, sizeof tmp), 0);
        CHECK_INT(drain_err(s, &err, tmp, sizeof tmp), 0);
        check_bytes(__FILE__, __LINE__, "session runtime out", out.data,
                    out.len, "2\n", 2);
        const char *want_err = "jq: error (at <stdin>:1): boom\n";
        check_bytes(__FILE__, __LINE__, "session runtime err", err.data,
                    err.len, want_err, strlen(want_err));
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_session_info(s, &info), BJ_OK);
        CHECK_INT(info.out_len, 2);
        CHECK_INT(info.err_len, strlen(want_err));
        CHECK_INT(info.exit_code, 0);
        CHECK_INT(info.had_runtime_error, 1);
        CHECK_INT(info.had_parse_error, 0);
        CHECK_INT(info.had_output_error, 0);
        CHECK_INT(info.halted, 0);
        CHECK_INT(bj_session_status(s), BJ_OK);
        CHECK_INT(bj_session_exit_code(s), 0);
        buf_free(&out);
        buf_free(&err);
        CHECK_INT(bj_session_free(s), BJ_OK);
        CHECK_INT(bj_program_free(prog), BJ_OK);
    }

    /* Session with -e updates exit code across feeds. */
    {
        bj_program_t prog = COMPILE_OK(".", NULL);
        bj_eval_options eso =
            opts_with_flags(BJ_EVAL_COMPACT | BJ_EVAL_EXIT_STATUS);
        bj_session_t s = 0;
        CHECK_INT(bj_session_new(prog, &eso, &s), BJ_OK);
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_session_info(s, &info), BJ_OK);
        CHECK_INT(info.exit_code, 4);
        CHECK_INT(bj_session_exit_code(s), 4);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"true\n", 5, 0), BJ_OK);
        CHECK_INT(bj_session_exit_code(s), 0);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"false\n", 6, 1), BJ_OK);
        CHECK_INT(bj_session_done(s), 1);
        CHECK_INT(bj_session_exit_code(s), 1);
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_session_info(s, &info), BJ_OK);
        CHECK_INT(info.exit_code, 1);
        CHECK_INT(info.out_len, 11);
        Buf out, err;
        buf_init(&out);
        buf_init(&err);
        uint8_t tmp[32];
        CHECK_INT(drain_out(s, &out, tmp, sizeof tmp), 0);
        CHECK_INT(drain_err(s, &err, tmp, sizeof tmp), 0);
        check_bytes(__FILE__, __LINE__, "session -e out", out.data, out.len,
                    "true\nfalse\n", 11);
        CHECK_INT(err.len, 0);
        buf_free(&out);
        buf_free(&err);
        CHECK_INT(bj_session_free(s), BJ_OK);
        CHECK_INT(bj_program_free(prog), BJ_OK);
    }

    /* Large stream: 3000 NDJSON docs with .[] -> 60000 outputs (~150 KB). */
    {
        const char *doc = "[0,1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18,19]\n";
        const size_t doc_len = strlen(doc);
        const size_t ndocs = 3000;
        Buf in;
        buf_init(&in);
        for (size_t i = 0; i < ndocs; i++)
            buf_push(&in, doc, doc_len);
        CHECK(in.len == ndocs * doc_len);

        bj_program_t prog = COMPILE_OK(".[]", NULL);
        uint8_t *expect = (uint8_t *)malloc(1u << 20);
        uint8_t experr[256];
        bj_eval_info oinfo;
        memset(&oinfo, 0xA5, sizeof oinfo);
        CHECK(expect != NULL);
        int rc = bj_program_eval(prog, in.data, in.len, &compact, expect,
                                 1u << 20, experr, sizeof experr, &oinfo);
        CHECK_INT(rc, BJ_OK);
        CHECK_INT(oinfo.out_len, 150000);
        CHECK_INT(oinfo.err_len, 0);
        CHECK_INT(oinfo.exit_code, 0);
        /* 60000 output lines. */
        size_t newlines = 0;
        for (size_t i = 0; i < (size_t)oinfo.out_len; i++)
            if (expect[i] == '\n')
                newlines++;
        CHECK_INT(newlines, 60000);

        bj_session_t s = 0;
        CHECK_INT(bj_session_new(prog, &compact, &s), BJ_OK);
        Buf got, goterr;
        buf_init(&got);
        buf_init(&goterr);
        uint8_t pullbuf[4096];
        uint8_t errbuf[256];
        size_t pos = 0;
        size_t feed_chunk = 257;
        while (pos < in.len) {
            size_t take = in.len - pos < feed_chunk ? in.len - pos : feed_chunk;
            int last = (pos + take == in.len);
            CHECK_INT(bj_session_feed(s, in.data + pos, take,
                                      last ? (uint8_t)1 : (uint8_t)0),
                      BJ_OK);
            pos += take;
            CHECK_INT(drain_out(s, &got, pullbuf, sizeof pullbuf), 0);
            CHECK_INT(drain_err(s, &goterr, errbuf, sizeof errbuf), 0);
        }
        CHECK_INT(drain_out(s, &got, pullbuf, sizeof pullbuf), 0);
        CHECK_INT(drain_err(s, &goterr, errbuf, sizeof errbuf), 0);
        CHECK_INT(bj_session_done(s), 1);
        CHECK_INT(bj_session_pull_out(s, pullbuf, sizeof pullbuf), 0);
        CHECK_INT(got.len, 150000);
        CHECK_INT(goterr.len, 0);
        if (expect)
            check_bytes(__FILE__, __LINE__, "large session out", got.data,
                        got.len, expect, (size_t)oinfo.out_len);
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_session_info(s, &info), BJ_OK);
        CHECK_INT(info.out_len, 150000);
        CHECK_INT(info.err_len, 0);
        CHECK_INT(info.exit_code, 0);
        CHECK_INT(info.had_runtime_error, 0);
        CHECK_INT(info.had_parse_error, 0);
        CHECK_INT(info.had_output_error, 0);
        CHECK_INT(info.halted, 0);
        CHECK_INT(bj_session_status(s), BJ_OK);
        CHECK_INT(bj_session_exit_code(s), 0);
        buf_free(&in);
        buf_free(&got);
        buf_free(&goterr);
        free(expect);
        CHECK_INT(bj_session_free(s), BJ_OK);
        CHECK_INT(bj_program_free(prog), BJ_OK);
    }

    /* Invalid handles, double free, free-without-program, zero-length pulls. */
    {
        bj_program_t prog = COMPILE_OK(".", NULL);
        bj_session_t s = 123;
        CHECK_INT(bj_program_free(0), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_program_free(999999), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_new(0, &compact, &s), BJ_ERR_INVALID_HANDLE);
        CHECK(s == 0);
        s = 123;
        CHECK_INT(bj_session_new(999999, &compact, &s),
                  BJ_ERR_INVALID_HANDLE);
        CHECK(s == 0);

        const uint64_t bogus = 999999;
        uint8_t buf[8];
        bj_eval_info info;
        memset(&info, 0xA5, sizeof info);

        /* Zero handle is invalid for every session operation. */
        CHECK_INT(bj_session_feed(0, (const uint8_t *)"1\n", 2, 0),
                  BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_out(0, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_err(0, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_info(0, &info), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_status(0), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_exit_code(0), -BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_done(0), 0);
        CHECK_INT(bj_session_free(0), BJ_ERR_INVALID_HANDLE);

        CHECK_INT(bj_session_feed(bogus, (const uint8_t *)"1\n", 2, 0),
                  BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_out(bogus, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_err(bogus, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_out(bogus, NULL, 0),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_err(bogus, NULL, 0),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_info(bogus, &info), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_status(bogus), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_exit_code(bogus), -BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_done(bogus), 0);
        CHECK_INT(bj_session_free(bogus), BJ_ERR_INVALID_HANDLE);

        /* Double free and operations on a freed session handle. */
        s = 0;
        CHECK_INT(bj_session_new(prog, &compact, &s), BJ_OK);
        CHECK(s != 0);
        CHECK_INT(bj_session_status(s), BJ_OK);
        CHECK_INT(bj_session_free(s), BJ_OK);
        CHECK_INT(bj_session_free(s), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_status(s), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"1\n", 2, 0),
                  BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_out(s, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_err(s, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_info(s, &info), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_exit_code(s), -BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_done(s), 0);

        /* Zero-length pull does not consume pending bytes. */
        CHECK_INT(bj_session_new(prog, &compact, &s), BJ_OK);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"1\n", 2, 1), BJ_OK);
        CHECK_INT(bj_session_pull_out(s, NULL, 0), 0);
        CHECK_INT(bj_session_pull_err(s, NULL, 0), 0);
        uint8_t small[8];
        memset(small, 0, sizeof small);
        int64_t n = bj_session_pull_out(s, small, sizeof small);
        CHECK_INT(n, 2);
        check_bytes(__FILE__, __LINE__, "zero-length pull kept data", small, 2,
                    "1\n", 2);
        CHECK_INT(bj_session_pull_out(s, small, sizeof small), 0);
        CHECK_INT(bj_session_pull_err(s, small, sizeof small), 0);
        CHECK_INT(bj_session_done(s), 1);
        CHECK_INT(bj_session_free(s), BJ_OK);

        /* Feed after EOF feed is rejected as an invalid argument. */
        CHECK_INT(bj_session_new(prog, &compact, &s), BJ_OK);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"1\n", 2, 1), BJ_OK);
        CHECK_INT(bj_session_feed(s, (const uint8_t *)"2\n", 2, 0),
                  BJ_ERR_INVALID_ARGUMENT);
        CHECK_INT(bj_session_feed(s, NULL, 0, 1), BJ_ERR_INVALID_ARGUMENT);
        CHECK_INT(bj_session_done(s), 1);
        CHECK_INT(bj_session_free(s), BJ_OK);

        /* Freeing the program makes session calls invalid; session_free
         * still frees the session handle. */
        bj_program_t p2 = COMPILE_OK(".", NULL);
        bj_session_t s2 = 0;
        CHECK_INT(bj_session_new(p2, &compact, &s2), BJ_OK);
        CHECK_INT(bj_session_status(s2), BJ_OK);
        CHECK_INT(bj_program_free(p2), BJ_OK);
        CHECK_INT(bj_session_status(s2), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_feed(s2, (const uint8_t *)"1\n", 2, 0),
                  BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_out(s2, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_pull_err(s2, buf, sizeof buf),
                  -(int64_t)BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_info(s2, &info), BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_exit_code(s2), -BJ_ERR_INVALID_HANDLE);
        CHECK_INT(bj_session_done(s2), 0);
        CHECK_INT(bj_session_free(s2), BJ_OK);
        CHECK_INT(bj_session_free(s2), BJ_ERR_INVALID_HANDLE);

        /* Freed program handle errors on eval and double free. */
        memset(&info, 0xA5, sizeof info);
        CHECK_INT(bj_program_eval(p2, (const uint8_t *)"1\n", 2, &compact,
                                  NULL, 0, NULL, 0, &info),
                  BJ_ERR_INVALID_HANDLE);
        CHECK_INT(info.err_len, strlen("libbj: invalid handle\n"));
        CHECK_INT(bj_program_free(p2), BJ_ERR_INVALID_HANDLE);

        CHECK_INT(bj_program_free(prog), BJ_OK);
    }
}

int main(void) {
    test_abi_and_options();
    test_basics();
    test_compile_config_and_errors();
    test_eval_buffer_protocol();
    test_multidoc_and_parse_errors();
    test_runtime_errors_and_exit_status();
    test_input_modes();
    test_sessions();

    if (failures != 0) {
        fprintf(stderr, "libbj_test: %d failure(s)\n", failures);
        return 1;
    }
    printf("libbj_test: all checks passed\n");
    return 0;
}
