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
/// Program handles are safe to share and evaluate concurrently from multiple
/// threads (`Send + Sync`). Each evaluation or session is independent.
pub struct Program {
    pub(crate) handle: u64,
}

impl std::fmt::Debug for Program {
    fn fmt(&self, f: &mut std::fmt::Formatter<'_>) -> std::fmt::Result {
        f.debug_struct("Program")
            .field("handle", &self.handle)
            .finish()
    }
}

impl Program {
    /// Compiles `filter` with default [`CompileOptions`].
    pub fn compile(filter: &str) -> Result<Self, Error> {
        Self::compile_with(filter, &CompileOptions::default())
    }

    /// Compiles `filter` with the given [`CompileOptions`].
    ///
    /// Compile errors carry the full jq error text in [`Error::message`]. If
    /// the error text exceeds the initial 8 KiB buffer, the filter is compiled
    /// again with an exact-sized buffer to retrieve the full message.
    pub fn compile_with(filter: &str, opts: &CompileOptions) -> Result<Self, Error> {
        let config = opts.config_json();
        let filter_bytes = filter.as_bytes();
        let filename_bytes = opts.filename.as_bytes();
        let config_bytes = config.as_bytes();

        let mut err_cap = COMPILE_ERR_CAP;
        let mut err_buf = vec![0u8; err_cap];
        let mut retried = false;

        loop {
            let mut out_program = 0u64;
            let mut err_len = 0u64;
            // SAFETY: all slice pointers are valid for their lengths (empty
            // slices pass NULL/0); output pointers point to live locals; the
            // error buffer is valid for `err_cap` bytes.
            let status = unsafe {
                ffi::bj_program_compile(
                    slice_ptr(filter_bytes),
                    filter_bytes.len(),
                    slice_ptr(filename_bytes),
                    filename_bytes.len(),
                    slice_ptr(config_bytes),
                    config_bytes.len(),
                    &mut out_program,
                    mut_slice_ptr(&mut err_buf),
                    err_cap,
                    &mut err_len,
                )
            };

            if status == libbj_sys::BJ_OK {
                if out_program == 0 {
                    return Err(Error::new(
                        ErrorKind::Abi,
                        "bj_program_compile returned a null program handle",
                    ));
                }
                return Ok(Self {
                    handle: out_program,
                });
            }

            let needed = match usize::try_from(err_len) {
                Ok(needed) => needed,
                Err(_) => {
                    return Err(Error::new(
                        ErrorKind::Internal,
                        "compile error length does not fit in usize",
                    ));
                }
            };

            if needed > err_cap && !retried {
                err_cap = needed;
                err_buf = vec![0u8; err_cap];
                retried = true;
                continue;
            }

            let Some(kind) = ErrorKind::from_status(status) else {
                return Err(Error::new(
                    ErrorKind::Abi,
                    format!("bj_program_compile: unexpected status {status}"),
                ));
            };
            let written = needed.min(err_cap).min(err_buf.len());
            let raw_message = String::from_utf8_lossy(&err_buf[..written]).into_owned();
            if raw_message.is_empty() {
                return Err(Error::from_status(status, "bj_program_compile"));
            }
            return Err(Error::new(kind, raw_message));
        }
    }

    /// Evaluates the program once over `input` with `opts`.
    ///
    /// This uses a streaming session internally so evaluation runs exactly
    /// once regardless of output size. Runtime/parse errors are reported in
    /// the returned [`EvalOutput`] (with the corresponding flags and exit
    /// code), not as `Err`; `Err` is reserved for API failures.
    pub fn eval(&self, input: &[u8], opts: &EvalOptions) -> Result<EvalOutput, Error> {
        let mut session = self.session(opts)?;
        if !opts.is_null_input() {
            session.feed_eof(input)?;
        }
        let mut stdout = Vec::new();
        let mut stderr = Vec::new();
        let info = drain_session(&mut session, &mut stdout, &mut stderr)?;
        Ok(EvalOutput {
            stdout,
            stderr,
            exit_code: info.exit_code,
            halted: info.halted,
            had_runtime_error: info.had_runtime_error,
            had_parse_error: info.had_parse_error,
            had_output_error: info.had_output_error,
        })
    }

    /// Convenience wrapper around [`eval`](Self::eval) for string input.
    pub fn eval_str(&self, input: &str, opts: &EvalOptions) -> Result<EvalOutput, Error> {
        self.eval(input.as_bytes(), opts)
    }

    /// Creates a streaming [`Session`] borrowing this program.
    pub fn session(&self, opts: &EvalOptions) -> Result<Session<'_>, Error> {
        Session::new(self, opts)
    }
}

impl Drop for Program {
    fn drop(&mut self) {
        if self.handle != 0 {
            // SAFETY: `self.handle` is an owned program handle freed once.
            let _ = unsafe { ffi::bj_program_free(self.handle) };
        }
    }
}

#[allow(dead_code)]
fn assert_program_send_sync() {
    fn assert<T: Send + Sync>() {}
    assert::<Program>();
}

fn slice_ptr(bytes: &[u8]) -> *const u8 {
    if bytes.is_empty() {
        std::ptr::null()
    } else {
        bytes.as_ptr()
    }
}

fn mut_slice_ptr(bytes: &mut [u8]) -> *mut u8 {
    if bytes.is_empty() {
        std::ptr::null_mut()
    } else {
        bytes.as_mut_ptr()
    }
}
