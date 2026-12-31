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
