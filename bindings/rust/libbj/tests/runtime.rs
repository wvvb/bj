use libbj::{EvalOptions, Program};

fn compact() -> EvalOptions {
    EvalOptions::default().compact()
}

#[test]
fn runtime_error_sets_exit_code_and_continues_ndjson() {
    let program = Program::compile(". + 1").unwrap();

    let single = program.eval(b"\"x\"", &compact()).unwrap();
    assert_eq!(single.exit_code, 5);
    assert!(single.stdout.is_empty());
    assert!(single.had_runtime_error);
    assert!(!single.had_parse_error);
    assert!(!single.halted);
    assert!(single.stderr_lossy().contains("jq: error (at <stdin>:"));

    let out = program.eval(b"\"x\"\n1\n\"y\"\n", &compact()).unwrap();
