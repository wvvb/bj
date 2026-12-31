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
