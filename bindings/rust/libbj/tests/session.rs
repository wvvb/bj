use libbj::{ErrorKind, EvalOptions, Program};

#[test]
fn session_streams_ndjson_and_matches_eval() {
    let program = Program::compile(".").unwrap();
    let opts = EvalOptions::default().compact();
    let mut session = program.session(&opts).unwrap();
    let mut buf = [0u8; 16];

    for chunk in br#"{"a":1}"#.chunks(2) {
        session.feed(chunk).unwrap();
    }
    session.feed(b"\n").unwrap();

    let mut first = Vec::new();
    loop {
        let n = session.pull_out(&mut buf).unwrap();
        if n == 0 {
            break;
        }
        first.extend_from_slice(&buf[..n]);
        if first.len() >= 8 {
            break;
        }
    }
    assert_eq!(first, b"{\"a\":1}\n");
    assert!(!session.done());

    for chunk in b"{\"a\":2}\n".chunks(3) {
        session.feed(chunk).unwrap();
    }
    let mut second = Vec::new();
    loop {
        let n = session.pull_out(&mut buf).unwrap();
        if n == 0 {
            break;
        }
        second.extend_from_slice(&buf[..n]);
        if second.len() >= 8 {
            break;
        }
    }
    assert_eq!(second, b"{\"a\":2}\n");

    session.finish().unwrap();
    let mut guard = 0usize;
    while !session.done() {
        let n = session.pull_out(&mut buf).unwrap();
        if n > 0 {
            second.extend_from_slice(&buf[..n]);
        }
        assert_eq!(session.pull_err(&mut buf).unwrap(), 0);
        guard += 1;
        assert!(guard < 10_000, "session did not become done");
    }
    loop {
        let n = session.pull_out(&mut buf).unwrap();
        let m = session.pull_err(&mut buf).unwrap();
        if n == 0 && m == 0 {
            break;
        }
        if n > 0 {
            second.extend_from_slice(&buf[..n]);
        }
        assert_eq!(m, 0);
    }
    assert_eq!(second, b"{\"a\":2}\n");

    let info = session.info().unwrap();
    assert_eq!(info.out_len, 16);
    assert_eq!(info.err_len, 0);
    assert_eq!(info.exit_code, 0);
    assert!(!info.halted);
    assert!(!info.had_runtime_error);
    assert!(!info.had_parse_error);
    assert!(!info.had_output_error);
    assert_eq!(session.exit_code().unwrap(), 0);
    assert_eq!(session.pull_out(&mut buf).unwrap(), 0);

    let eval_out = program.eval(b"{\"a\":1}\n{\"a\":2}\n", &opts).unwrap();
    assert_eq!(eval_out.stdout, b"{\"a\":1}\n{\"a\":2}\n");
    assert_eq!(eval_out.exit_code, 0);

    let err = session.feed(b"x").unwrap_err();
    assert_eq!(err.kind(), ErrorKind::InvalidArgument);
    let err = session.finish().unwrap_err();
    assert_eq!(err.kind(), ErrorKind::InvalidArgument);
}

#[test]
fn session_read_out_chunk_splits_output() {
    let program = Program::compile("map(.id)").unwrap();
    let opts = EvalOptions::default().compact();
    let mut session = program.session(&opts).unwrap();
    session.feed_eof(br#"[{"id":1},{"id":2}]"#).unwrap();

    let mut out = Vec::new();
    let mut guard = 0usize;
    while !session.done() {
        let chunk = session.read_out_chunk(2).unwrap();
        assert!(chunk.len() <= 2);
        out.extend_from_slice(&chunk);
        guard += 1;
        assert!(guard < 10_000, "session did not finish");
    }
    loop {
        let chunk = session.read_out_chunk(2).unwrap();
        if chunk.is_empty() {
            break;
        }
        out.extend_from_slice(&chunk);
    }
    assert_eq!(out, b"[1,2]\n");
    assert_eq!(session.info().unwrap().out_len, 6);
    assert_eq!(session.read_out_chunk(0).unwrap(), Vec::<u8>::new());
}

#[test]
fn null_input_session_is_done_at_creation() {
    let program = Program::compile("1").unwrap();
    let opts = EvalOptions::default().compact().null_input();
    let mut session = program.session(&opts).unwrap();
    assert!(session.done());

    let err = session.feed(b"{}").unwrap_err();
    assert_eq!(err.kind(), ErrorKind::InvalidArgument);
    let err = session.finish().unwrap_err();
    assert_eq!(err.kind(), ErrorKind::InvalidArgument);

    let mut out = Vec::new();
    let mut buf = [0u8; 8];
    loop {
        let n = session.pull_out(&mut buf).unwrap();
        if n == 0 {
            break;
        }
        out.extend_from_slice(&buf[..n]);
    }
    assert_eq!(out, b"1\n");
    assert_eq!(session.pull_err(&mut buf).unwrap(), 0);

    let info = session.info().unwrap();
    assert_eq!(info.out_len, 2);
    assert_eq!(info.exit_code, 0);
    assert_eq!(session.exit_code().unwrap(), 0);
}

#[test]
fn session_parse_error_sets_info_and_stderr() {
    let program = Program::compile(".").unwrap();
    let opts = EvalOptions::default().compact();
    let mut session = program.session(&opts).unwrap();
    let (stdout, stderr, info) = session.feed_all_and_drain(b"not json").unwrap();
    assert!(stdout.is_empty());
    assert!(session.done());
    assert_eq!(info.exit_code, 5);
    assert!(info.had_parse_error);
    assert!(!info.had_runtime_error);
    assert!(String::from_utf8_lossy(&stderr).contains("jq: parse error:"));
    assert_eq!(info.err_len as usize, stderr.len());
    assert_eq!(info.out_len as usize, stdout.len());
    assert_eq!(session.exit_code().unwrap(), 5);
    assert!(session.info().unwrap().had_parse_error);
}

#[test]
fn drop_many_programs_and_sessions() {
    for i in 0..64u32 {
        let program = Program::compile("map(.id)").unwrap();
        let opts = EvalOptions::default().compact();
        let input = format!("[{{\"id\":{i}}}]");
        let out = program.eval(input.as_bytes(), &opts).unwrap();
        assert_eq!(out.stdout_lossy(), format!("[{i}]\n"));
        {
            let mut session = program.session(&opts).unwrap();
            session.feed(b"[").unwrap();
            // Drop an unfinished session without EOF.
        }
        {
            let mut session = program.session(&opts).unwrap();
            session.feed_eof(input.as_bytes()).unwrap();
            // Drop without draining output.
        }
    }
}
