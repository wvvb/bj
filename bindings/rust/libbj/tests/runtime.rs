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
    assert_eq!(out.stdout, b"2\n");
    assert_eq!(out.exit_code, 5);
    assert!(out.had_runtime_error);
    assert!(!out.had_parse_error);
    assert!(!out.halted);
    let stderr = out.stderr_lossy();
    assert_eq!(
        stderr.matches("jq: error (at <stdin>:").count(),
        2,
        "stderr: {stderr:?}"
    );
}

#[test]
fn parse_error_stops_and_sets_exit_code() {
    let program = Program::compile(".").unwrap();
    let out = program.eval(b"1\nnot json\n2\n", &compact()).unwrap();
    assert_eq!(out.stdout, b"1\n");
    assert_eq!(out.exit_code, 5);
    assert!(out.had_parse_error);
    assert!(!out.had_runtime_error);
    assert!(!out.halted);
    assert!(out.stderr_lossy().contains("jq: parse error:"));
}

#[test]
fn halt_and_halt_error() {
    let program = Program::compile("halt").unwrap();
    let out = program.eval(b"1", &compact()).unwrap();
    assert!(out.halted);
    assert_eq!(out.exit_code, 0);
    assert!(out.stdout.is_empty());
    assert!(out.stderr.is_empty());
    assert!(!out.had_runtime_error);

    let program = Program::compile("halt_error(7)").unwrap();
    let out = program.eval(b"1", &compact()).unwrap();
    assert!(out.halted);
    assert_eq!(out.exit_code, 7);
    assert!(out.stdout.is_empty());
    assert_eq!(out.stderr, b"1\n");

    let program = Program::compile("halt_error").unwrap();
    let out = program.eval(b"1", &compact()).unwrap();
    assert!(out.halted);
    assert_eq!(out.exit_code, 5);
    assert!(out.stdout.is_empty());
    assert_eq!(out.stderr, b"1\n");
}

#[test]
fn exit_status_option() {
    let program = Program::compile(".").unwrap();
    let opts = EvalOptions::default().compact().exit_status();

    assert_eq!(program.eval(b"1", &opts).unwrap().exit_code, 0);
    assert_eq!(program.eval(b"true", &opts).unwrap().exit_code, 0);
    assert_eq!(program.eval(b"false", &opts).unwrap().exit_code, 1);
    assert_eq!(program.eval(b"null", &opts).unwrap().exit_code, 1);

    let empty = Program::compile("empty").unwrap();
    let out = empty.eval(b"null", &opts).unwrap();
    assert_eq!(out.exit_code, 4);
    assert!(out.stdout.is_empty());
    assert!(out.stderr.is_empty());

    let failing = Program::compile("error(\"boom\")").unwrap();
    let out = failing.eval(b"null", &opts).unwrap();
    assert_eq!(out.exit_code, 5);
    assert!(out.had_runtime_error);
    assert!(out.stderr_lossy().contains("boom"));
}

#[test]
fn debug_writes_to_stderr() {
    let program = Program::compile("debug").unwrap();
    let out = program.eval(b"1", &compact()).unwrap();
    assert_eq!(out.stdout, b"1\n");
    assert_eq!(out.stderr, b"[\"DEBUG:\",1]\n");
    assert_eq!(out.exit_code, 0);
    assert!(!out.had_runtime_error);
}

#[test]
fn raw_output0_rejects_nul() {
    let program = Program::compile(r#""a\u0000b""#).unwrap();
    let opts = EvalOptions::default().compact().raw_output0();
    let out = program.eval(b"1", &opts).unwrap();
    assert_eq!(out.exit_code, 5);
    assert!(out.stdout.is_empty());
    let stderr = out.stderr_lossy();
    assert!(
        stderr.contains("NUL") || stderr.contains("raw-output0"),
        "stderr: {stderr:?}"
    );
    assert!(out.had_output_error || out.had_runtime_error);
}
