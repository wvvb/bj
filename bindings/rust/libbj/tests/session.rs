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
