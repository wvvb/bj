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
    pub had_output_error: bool,
}

impl EvalInfo {
    fn from_sys(raw: BjEvalInfo) -> Self {
        Self {
            out_len: raw.out_len,
            err_len: raw.err_len,
            exit_code: raw.exit_code,
            halted: raw.halted != 0,
            had_runtime_error: raw.had_runtime_error != 0,
            had_parse_error: raw.had_parse_error != 0,
            had_output_error: raw.had_output_error != 0,
        }
    }
}

/// Streaming evaluation session for a compiled [`Program`].
///
/// A session is single-threaded (`!Send` and `!Sync`) and borrows its program.
/// Feed input with [`feed`](Self::feed)/[`feed_eof`](Self::feed_eof), pull
/// output with [`pull_out`](Self::pull_out) and [`pull_err`](Self::pull_err),
/// and inspect cumulative state with [`info`](Self::info) and
/// [`done`](Self::done).
///
