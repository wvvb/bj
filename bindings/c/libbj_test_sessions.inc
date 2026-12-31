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
