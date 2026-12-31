use libbj::{CompileOptions, ErrorKind, EvalOptions, Program};

fn compact() -> EvalOptions {
    EvalOptions::default().compact()
}

#[test]
fn default_config_is_empty_object() {
    assert_eq!(CompileOptions::default().config_json(), "{}");
    let program = Program::compile_with(".", &CompileOptions::default()).unwrap();
    let out = program.eval(b"1", &compact()).unwrap();
    assert_eq!(out.stdout, b"1\n");
}

#[test]
fn config_json_encodes_all_fields() {
    let opts = CompileOptions::default()
        .arg("a", "b")
        .arg_json("obj", r#"{"k":[1,2]}"#)
        .positional("p1")
        .positional_json("42")
        .library_path("/tmp/lib")
        .jq_origin("jq:origin")
        .prog_origin("prog:origin");
    assert_eq!(
        opts.config_json(),
        r#"{"args":{"a":"b","obj":{"k":[1,2]}},"positional":["p1",42],"library_paths":["/tmp/lib"],"jq_origin":"jq:origin","prog_origin":"prog:origin"}"#
    );
}

#[test]
fn config_json_escapes_strings() {
    let opts = CompileOptions::default().arg("k\"\\", "v\n\t\"\\\u{0001}é");
    assert_eq!(
        opts.config_json(),
        r#"{"args":{"k\"\\":"v\n\t\"\\\u0001é"}}"#
    );
}

#[test]
fn duplicate_named_arg_replaces_and_clone_works() {
    let opts = CompileOptions::default().arg("x", "a").arg("x", "b");
    assert_eq!(opts.config_json(), r#"{"args":{"x":"b"}}"#);
    let cloned = opts.clone();
    assert_eq!(cloned.config_json(), opts.config_json());
}

#[test]
fn named_and_positional_args_are_available() {
    let opts = CompileOptions::default()
        .arg("name", "world")
        .arg("num", "42")
        .arg_json("obj", r#"{"k":[1,2]}"#)
        .positional("first")
        .positional_json(r#"{"p":true}"#);
    let program = Program::compile_with(
        "[$name, $num, $obj, $ARGS.named.name, $ARGS.named.num, $ARGS.named.obj, $ARGS.positional[0], $ARGS.positional[1]]",
        &opts,
    )
    .unwrap();
    let out = program.eval(b"null", &compact()).unwrap();
    assert_eq!(out.exit_code, 0, "stderr: {}", out.stderr_lossy());
    assert_eq!(
        out.stdout_lossy(),
        "[\"world\",\"42\",{\"k\":[1,2]},\"world\",\"42\",{\"k\":[1,2]},\"first\",{\"p\":true}]\n"
    );
}

#[test]
fn build_configuration_is_available() {
    let program = Program::compile("$JQ_BUILD_CONFIGURATION | type").unwrap();
    let out = program.eval(b"null", &compact()).unwrap();
    assert_eq!(out.exit_code, 0, "stderr: {}", out.stderr_lossy());
    assert_eq!(out.stdout_lossy(), "\"string\"\n");
}

#[test]
fn filename_option_compiles_and_runs() {
    let opts = CompileOptions::default().filename("filter.jq");
    let program = Program::compile_with(".", &opts).unwrap();
    let out = program.eval(b"1", &compact()).unwrap();
    assert_eq!(out.stdout, b"1\n");
}

#[test]
fn compile_error_reports_jq_text() {
    let err = Program::compile("1 +").unwrap_err();
    assert_eq!(err.kind(), ErrorKind::Compile);
    let msg = err.message();
    assert!(!msg.is_empty());
    assert!(msg.contains("jq:"), "message: {msg}");
    assert!(msg.contains("compile error"), "message: {msg}");
    assert_eq!(err.to_string(), msg);
    assert!(std::error::Error::source(&err).is_none());
    let owned = err.clone().into_message();
    assert_eq!(owned, msg);
}

#[test]
fn compile_error_reads_full_message_past_initial_buffer() {
    let filter = "a".repeat(10_000);
    let err = Program::compile(&filter).unwrap_err();
    assert_eq!(err.kind(), ErrorKind::Compile);
    assert!(
        err.message().len() > 8192,
        "compile error message was truncated at {} bytes",
        err.message().len()
    );
    assert!(err.message().contains("compile error"), "message tail: ...");
}

#[test]
fn invalid_raw_json_config_is_invalid_argument() {
    let opts = CompileOptions::default().arg_json("x", "{not json");
    let err = Program::compile_with("$x", &opts).unwrap_err();
    assert_eq!(err.kind(), ErrorKind::InvalidArgument);
}

#[test]
fn error_display_uses_default_when_message_empty() {
    let err = libbj::Error::new(ErrorKind::Busy, "");
    assert_eq!(err.to_string(), "busy");
    let err = libbj::Error::new(ErrorKind::Internal, "explicit");
    assert_eq!(err.to_string(), "explicit");
    assert_eq!(err.message(), "explicit");
}
