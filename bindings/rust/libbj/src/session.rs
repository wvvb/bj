use std::marker::PhantomData;

use libbj_sys::{ffi, BjEvalInfo};

use crate::error::{Error, ErrorKind};
use crate::options::EvalOptions;
use crate::program::Program;

/// Snapshot of a session's evaluation state.
#[derive(Copy, Clone, Debug, Default, PartialEq, Eq)]
pub struct EvalInfo {
    /// Total stdout bytes produced by the session.
    pub out_len: u64,
    /// Total stderr bytes produced by the session.
    pub err_len: u64,
    /// jq CLI-style exit code (0..=255).
    pub exit_code: i32,
    /// Whether `halt`/`halt_error` stopped evaluation.
    pub halted: bool,
    /// Whether a runtime error occurred.
    pub had_runtime_error: bool,
    /// Whether an input parse error occurred.
    pub had_parse_error: bool,
    /// Whether an output error occurred.
