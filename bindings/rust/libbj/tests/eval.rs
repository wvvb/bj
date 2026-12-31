use libbj::{EvalOptions, Program};

#[test]
fn compact_map_basic_and_metadata() {
    let program = Program::compile("map(.id)").unwrap();
    let out = program
        .eval(br#"[{"id":1},{"id":2}]"#, &EvalOptions::default().compact())
        .unwrap();
    assert_eq!(out.stdout, b"[1,2]\n");
    assert!(out.stderr.is_empty());
    assert_eq!(out.exit_code, 0);
    assert!(!out.halted);
    assert!(!out.had_runtime_error);
    assert!(!out.had_parse_error);
    assert!(!out.had_output_error);
    assert_eq!(out.stdout_lossy(), "[1,2]\n");
    assert_eq!(out.stderr_lossy(), "");
    assert_eq!(out.into_stdout(), b"[1,2]\n".to_vec());
}

#[test]
fn pretty_default_indent_and_eval_str() {
    let program = Program::compile("map(.id)").unwrap();
    let out = program
        .eval(br#"[{"id":1},{"id":2}]"#, &EvalOptions::default())
        .unwrap();
    assert_eq!(out.exit_code, 0);
    assert_eq!(out.stdout_lossy(), "[\n  1,\n  2\n]\n");

    let out = program
        .eval_str(r#"[{"id":7}]"#, &EvalOptions::default().compact())
        .unwrap();
    assert_eq!(out.stdout, b"[7]\n");
}

#[test]
fn output_formatting_options() {
    let dot = Program::compile(".").unwrap();
    let compact = EvalOptions::default().compact();

    // raw
    let out = dot.eval(b"\"hi\"", &compact.raw()).unwrap();
    assert_eq!(out.stdout, b"hi\n");

    // join (raw without newline)
    let twice = Program::compile("., .").unwrap();
    let out = twice.eval(b"\"hi\"", &compact.join()).unwrap();
    assert_eq!(out.stdout, b"hihi");

    // raw_output0
    let out = dot.eval(b"\"hi\"", &compact.raw_output0()).unwrap();
    assert_eq!(out.stdout, b"hi\0");

    // sort keys
    let out = dot.eval(br#"{"b":1,"a":2}"#, &compact.sort_keys()).unwrap();
    assert_eq!(out.stdout, b"{\"a\":2,\"b\":1}\n");

    // ascii
    let out = dot.eval("\"é\"".as_bytes(), &compact.ascii()).unwrap();
    assert_eq!(out.stdout, b"\"\\u00e9\"\n");

    // indent
    let out = dot
        .eval(b"{\"a\":1}", &EvalOptions::default().indent(4))
        .unwrap();
    assert_eq!(out.stdout, b"{\n    \"a\": 1\n}\n");
    let out = dot
        .eval(b"{\"a\":1}", &EvalOptions::default().indent(0))
        .unwrap();
    assert_eq!(out.stdout, b"{\n\"a\": 1\n}\n");
    // Values above 7 are clamped to 7.
    let out = dot
        .eval(b"{\"a\":1}", &EvalOptions::default().indent(9))
        .unwrap();
    assert_eq!(out.stdout, b"{\n       \"a\": 1\n}\n");

    // tab
    let out = dot
        .eval(b"{\"a\":1}", &EvalOptions::default().tab())
        .unwrap();
    assert_eq!(out.stdout, b"{\n\t\"a\": 1\n}\n");

    // compact wins over tab and indent, in either builder order.
    let out = dot
        .eval(b"{\"a\":1}", &EvalOptions::default().tab().compact())
        .unwrap();
    assert_eq!(out.stdout, b"{\"a\":1}\n");
    let out = dot
        .eval(b"{\"a\":1}", &EvalOptions::default().compact().tab())
        .unwrap();
    assert_eq!(out.stdout, b"{\"a\":1}\n");
    let out = dot
        .eval(b"{\"a\":1}", &EvalOptions::default().indent(4).compact())
        .unwrap();
    assert_eq!(out.stdout, b"{\"a\":1}\n");
}

#[test]
fn input_mode_options() {
    let dot = Program::compile(".").unwrap();
    let compact = EvalOptions::default().compact();

    // slurp JSON docs into an array
    let out = dot.eval(b"1\n2\n", &compact.slurp()).unwrap();
    assert_eq!(out.stdout, b"[1,2]\n");
    assert_eq!(out.exit_code, 0);

    // raw_input reads one string per line
    let out = dot.eval(b"a\nb\n", &compact.raw_input()).unwrap();
    assert_eq!(out.stdout, b"\"a\"\n\"b\"\n");
    assert_eq!(out.exit_code, 0);

    // raw_input + slurp reads the whole input as one string
    let out = dot.eval(b"a\nb\n", &compact.raw_input().slurp()).unwrap();
    assert_eq!(out.stdout, b"\"a\\nb\\n\"\n");
    assert_eq!(out.exit_code, 0);

    // null_input ignores the input bytes entirely
    let one = Program::compile("1").unwrap();
    let out = one.eval(b"not json at all", &compact.null_input()).unwrap();
    assert_eq!(out.stdout, b"1\n");
    assert_eq!(out.exit_code, 0);
    assert!(!out.had_parse_error);
    assert!(out.stderr.is_empty());

    // inputs yields empty (unsupported by the C ABI)
    let inputs = Program::compile("[inputs]").unwrap();
    let out = inputs.eval(b"1\n2\n", &compact.null_input()).unwrap();
    assert_eq!(out.stdout, b"[]\n");
    assert_eq!(out.exit_code, 0);

    // seq parses and emits RS-prefixed JSON sequence
    let out = dot.eval(b"\x1e1\n\x1e2\n", &compact.seq()).unwrap();
    assert_eq!(out.stdout, b"\x1e1\n\x1e2\n");
    assert_eq!(out.exit_code, 0);
}

#[test]
fn color_options_and_precedence() {
    let dot = Program::compile(".").unwrap();
    let compact = EvalOptions::default().compact();

    let out = dot.eval(b"1", &compact.color()).unwrap();
    assert_eq!(out.exit_code, 0);
    assert!(
        out.stdout.contains(&0x1b),
        "expected ANSI escape in {:?}",
        out.stdout
    );
    assert!(out.stdout.ends_with(b"\n"));

    // no_color wins over color regardless of builder order.
    let out = dot.eval(b"1", &compact.color().no_color()).unwrap();
    assert_eq!(out.stdout, b"1\n");
    let out = dot.eval(b"1", &compact.no_color().color()).unwrap();
    assert_eq!(out.stdout, b"1\n");
}

#[test]
fn abi_version_is_nonzero() {
    assert!(libbj::abi_version() > 0);
}
