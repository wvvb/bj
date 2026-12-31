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

#include "libbj_test_compile.inc"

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

#include "libbj_test_sessions.inc"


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
