use libbj_sys::ffi;

use crate::compile::CompileOptions;
use crate::error::{Error, ErrorKind};
use crate::options::EvalOptions;
use crate::session::{drain_session, Session};

const COMPILE_ERR_CAP: usize = 8192;

/// Result of evaluating a program over one input.
#[derive(Clone, Debug, Default, PartialEq, Eq)]
pub struct EvalOutput {
    /// Bytes written to stdout.
    pub stdout: Vec<u8>,
    /// Bytes written to stderr (errors and `debug` side effects).
    pub stderr: Vec<u8>,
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

impl EvalOutput {
    /// Returns stdout decoded as UTF-8, replacing invalid sequences.
    pub fn stdout_lossy(&self) -> String {
        String::from_utf8_lossy(&self.stdout).into_owned()
    }

    /// Returns stderr decoded as UTF-8, replacing invalid sequences.
    pub fn stderr_lossy(&self) -> String {
        String::from_utf8_lossy(&self.stderr).into_owned()
    }

    /// Consumes the output and returns raw stdout bytes.
    pub fn into_stdout(self) -> Vec<u8> {
        self.stdout
    }
}

/// A compiled, immutable jq program.
///
