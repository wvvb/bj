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
