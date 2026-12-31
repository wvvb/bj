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
