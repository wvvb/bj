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
/// A session created with [`EvalOptions::null_input`] is already done at
/// creation; feeding it returns [`ErrorKind::InvalidArgument`]. Feeding after
/// EOF or after the session is done also returns `InvalidArgument`.
pub struct Session<'a> {
    handle: u64,
    _program: PhantomData<&'a Program>,
    // Conservative marker: sessions are not safe to send or share across threads.
    _not_send_sync: PhantomData<*const ()>,
}

impl<'a> Session<'a> {
    pub(crate) fn new(program: &'a Program, opts: &EvalOptions) -> Result<Self, Error> {
        let sys_opts = opts.to_sys();
        let mut handle = 0u64;
        // SAFETY: `program.handle` is a live program handle for the lifetime of
        // the borrow, `sys_opts` is a valid initialized options struct, and
        // `handle` is a valid out pointer.
        let status = unsafe { ffi::bj_session_new(program.handle, &sys_opts, &mut handle) };
        if status != libbj_sys::BJ_OK {
            return Err(Error::from_status(status, "bj_session_new"));
        }
        if handle == 0 {
            return Err(Error::new(
                ErrorKind::Abi,
                "bj_session_new returned a null handle",
            ));
        }
        Ok(Self {
            handle,
            _program: PhantomData,
            _not_send_sync: PhantomData,
        })
    }

    /// Feeds input bytes without signaling EOF.
    pub fn feed(&mut self, data: &[u8]) -> Result<(), Error> {
        self.feed_raw(data, 0)
    }

    /// Feeds input bytes and signals EOF.
    pub fn feed_eof(&mut self, data: &[u8]) -> Result<(), Error> {
        self.feed_raw(data, 1)
    }

    /// Signals EOF with no additional input.
    pub fn finish(&mut self) -> Result<(), Error> {
        self.feed_raw(&[], 1)
    }

    fn feed_raw(&mut self, data: &[u8], eof: u8) -> Result<(), Error> {
        // SAFETY: `self.handle` is a live session handle; the data pointer is
        // valid for `data.len()` bytes (or null when empty), and the call does
        // not retain the pointer past return.
        let status = unsafe { ffi::bj_session_feed(self.handle, slice_ptr(data), data.len(), eof) };
        if status != libbj_sys::BJ_OK {
            return Err(Error::from_status(status, "bj_session_feed"));
        }
        Ok(())
    }

    /// Pulls available stdout bytes into `buf`, returning the number copied.
    ///
    /// Returns `Ok(0)` when no output is currently available (more input is
    /// needed or the session is done).
    pub fn pull_out(&mut self, buf: &mut [u8]) -> Result<usize, Error> {
        // SAFETY: `self.handle` is a live session handle; `buf` is valid for
        // writes for `buf.len()` bytes (or null when empty).
        let raw = unsafe { ffi::bj_session_pull_out(self.handle, slice_mut_ptr(buf), buf.len()) };
        pull_result(raw, "bj_session_pull_out")
    }

    /// Pulls available stderr bytes into `buf`, returning the number copied.
    pub fn pull_err(&mut self, buf: &mut [u8]) -> Result<usize, Error> {
        // SAFETY: `self.handle` is a live session handle; `buf` is valid for
        // writes for `buf.len()` bytes (or null when empty).
        let raw = unsafe { ffi::bj_session_pull_err(self.handle, slice_mut_ptr(buf), buf.len()) };
        pull_result(raw, "bj_session_pull_err")
    }

    /// Allocates a buffer of at most `max` bytes, pulls output into it, and
    /// returns the filled prefix (possibly empty).
    ///
    /// Calling this with `max > 0` drives session processing via
    /// [`pull_out`](Self::pull_out). `max == 0` returns an empty vector
    /// without calling into the library.
    pub fn read_out_chunk(&mut self, max: usize) -> Result<Vec<u8>, Error> {
        if max == 0 {
            return Ok(Vec::new());
        }
        let mut buf = vec![0u8; max];
        let n = self.pull_out(&mut buf)?;
        buf.truncate(n);
        Ok(buf)
    }

    /// Returns cumulative evaluation info.
    pub fn info(&self) -> Result<EvalInfo, Error> {
        let mut raw = BjEvalInfo::default();
        // SAFETY: `self.handle` is live and `raw` is a valid out pointer.
        let status = unsafe { ffi::bj_session_info(self.handle, &mut raw) };
        if status != libbj_sys::BJ_OK {
            return Err(Error::from_status(status, "bj_session_info"));
        }
        Ok(EvalInfo::from_sys(raw))
    }

    /// Returns whether the session has finished processing.
    pub fn done(&self) -> bool {
        // SAFETY: `self.handle` is live until `Drop`.
        unsafe { ffi::bj_session_done(self.handle) != 0 }
    }

    /// Returns the current/final jq exit code.
    pub fn exit_code(&self) -> Result<i32, Error> {
        // SAFETY: `self.handle` is live until `Drop`.
        let raw = unsafe { ffi::bj_session_exit_code(self.handle) };
        if raw >= 0 {
            return Ok(raw);
        }
        let status = match raw.checked_neg() {
            Some(status) => status,
            None => libbj_sys::BJ_ERR_INTERNAL,
        };
        Err(Error::from_status(status, "bj_session_exit_code"))
    }

    /// Feeds `input` with EOF, then drains all stdout/stderr until done.
    ///
    /// The session must not already be done (for example with
    /// [`EvalOptions::null_input`], which is done at creation).
    pub fn feed_all_and_drain(
        &mut self,
        input: &[u8],
    ) -> Result<(Vec<u8>, Vec<u8>, EvalInfo), Error> {
        self.feed_eof(input)?;
        let mut stdout = Vec::new();
        let mut stderr = Vec::new();
        let info = drain_session(self, &mut stdout, &mut stderr)?;
        Ok((stdout, stderr, info))
    }
}

impl Drop for Session<'_> {
    fn drop(&mut self) {
        if self.handle != 0 {
            // SAFETY: `self.handle` is owned by this session and freed once.
            let _ = unsafe { ffi::bj_session_free(self.handle) };
        }
    }
}

pub(crate) fn drain_session(
    session: &mut Session<'_>,
    stdout: &mut Vec<u8>,
    stderr: &mut Vec<u8>,
) -> Result<EvalInfo, Error> {
    const CHUNK: usize = 8192;
    let mut out_buf = [0u8; CHUNK];
    let mut err_buf = [0u8; CHUNK];

    // With EOF already fed, pull output until the session reports done (or
    // pulls no more bytes). Then drain both streams to zero as required.
    while !session.done() {
        let out_n = session.pull_out(&mut out_buf)?;
        if out_n > 0 {
            stdout.extend_from_slice(&out_buf[..out_n]);
        }
        let err_n = session.pull_err(&mut err_buf)?;
        if err_n > 0 {
            stderr.extend_from_slice(&err_buf[..err_n]);
        }
    }
    loop {
        let out_n = session.pull_out(&mut out_buf)?;
        let err_n = session.pull_err(&mut err_buf)?;
        if out_n > 0 {
            stdout.extend_from_slice(&out_buf[..out_n]);
        }
        if err_n > 0 {
            stderr.extend_from_slice(&err_buf[..err_n]);
        }
        if out_n == 0 && err_n == 0 {
            break;
        }
    }
    session.info()
}

fn pull_result(raw: i64, context: &str) -> Result<usize, Error> {
    if raw >= 0 {
        return usize::try_from(raw).map_err(|_| {
            Error::new(
                ErrorKind::Internal,
                format!("{context}: byte count does not fit in usize"),
            )
        });
    }
    let status = if raw >= i64::from(i32::MIN) && raw <= i64::from(i32::MAX) {
        match (raw as i32).checked_neg() {
            Some(status) => status,
            None => libbj_sys::BJ_ERR_INTERNAL,
        }
    } else {
        libbj_sys::BJ_ERR_INTERNAL
    };
    Err(Error::from_status(status, context))
}

fn slice_ptr(bytes: &[u8]) -> *const u8 {
    if bytes.is_empty() {
        std::ptr::null()
    } else {
        bytes.as_ptr()
    }
}

fn slice_mut_ptr(bytes: &mut [u8]) -> *mut u8 {
    if bytes.is_empty() {
        std::ptr::null_mut()
    } else {
        bytes.as_mut_ptr()
    }
}
