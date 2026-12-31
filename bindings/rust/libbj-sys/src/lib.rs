//! Raw FFI declarations for the `libbj` C ABI.
//!
//! This crate contains no wrapper logic or safety guarantees beyond the layout
//! assertions below. Most callers should use the safe `libbj` crate instead.
//!
//! The native archive `libbj.a` is located through `LIBBJ_LIB_DIR` if set,
//! otherwise `<repo_root>/target/libbj`. The archive is only required at link
//! time; `cargo check` works before the library has been built.

#![no_std]
#![deny(unsafe_op_in_unsafe_fn)]

use core::mem::{offset_of, size_of};

/// Status code: success.
pub const BJ_OK: i32 = 0;
/// Status code: invalid argument.
pub const BJ_ERR_INVALID_ARGUMENT: i32 = 1;
/// Status code: invalid handle.
pub const BJ_ERR_INVALID_HANDLE: i32 = 2;
/// Status code: compile error.
pub const BJ_ERR_COMPILE: i32 = 3;
/// Status code: internal error.
pub const BJ_ERR_INTERNAL: i32 = 4;
/// Status code: output/stderr buffer too small.
pub const BJ_ERR_BUFFER_TOO_SMALL: i32 = 5;
/// Status code: handle busy.
pub const BJ_ERR_BUSY: i32 = 6;

/// Eval flag: compact output (`-c`).
pub const BJ_EVAL_COMPACT: u32 = 1;
/// Eval flag: tab indentation (`--tab`).
pub const BJ_EVAL_TAB: u32 = 2;
/// Eval flag: sort object keys (`-S`).
pub const BJ_EVAL_SORT_KEYS: u32 = 4;
/// Eval flag: ASCII-only output (`-a`).
pub const BJ_EVAL_ASCII: u32 = 8;
/// Eval flag: raw output (`-r`).
pub const BJ_EVAL_RAW: u32 = 16;
/// Eval flag: join output (`-j`).
pub const BJ_EVAL_JOIN: u32 = 32;
/// Eval flag: NUL-terminated raw output (`--raw-output0`).
pub const BJ_EVAL_RAW0: u32 = 64;
/// Eval flag: slurp inputs (`-s`).
pub const BJ_EVAL_SLURP: u32 = 128;
/// Eval flag: raw input (`-R`).
pub const BJ_EVAL_RAW_INPUT: u32 = 256;
/// Eval flag: null input (`-n`).
pub const BJ_EVAL_NULL_INPUT: u32 = 512;
/// Eval flag: JSON sequence input/output (`--seq`).
pub const BJ_EVAL_SEQ: u32 = 1024;
/// Eval flag: colored output (`-C`).
pub const BJ_EVAL_COLOR: u32 = 2048;
/// Eval flag: disable colored output (`-M`).
pub const BJ_EVAL_NO_COLOR: u32 = 4096;
/// Eval flag: exit status based on output (`-e`).
pub const BJ_EVAL_EXIT_STATUS: u32 = 8192;
/// Eval flag: streaming parser (`--stream`).
pub const BJ_EVAL_STREAM: u32 = 16384;
/// Eval flag: streaming parser with errors (`--stream-errors`).
pub const BJ_EVAL_STREAM_ERRORS: u32 = 32768;

/// Required value for [`BjEvalOptions::struct_size`].
pub const BJ_EVAL_OPTIONS_SIZE: u32 = 16;
/// Size of [`BjEvalInfo`] in bytes.
pub const BJ_EVAL_INFO_SIZE: u32 = 32;

/// Options passed to evaluation and session creation.
#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct BjEvalOptions {
    /// Must be [`BJ_EVAL_OPTIONS_SIZE`] (16).
    pub struct_size: u32,
    /// Bitwise OR of `BJ_EVAL_*` flags.
    pub flags: u32,
    /// Pretty-print indentation width (default 2, valid 0..=7).
    pub indent: i32,
    /// Reserved, must be zero.
    pub reserved: u32,
}

/// Evaluation result metadata.
#[repr(C)]
#[derive(Copy, Clone, Debug, Default)]
pub struct BjEvalInfo {
    /// Total stdout bytes (one-shot required length; session cumulative).
    pub out_len: u64,
    /// Total stderr bytes (one-shot required length; session cumulative).
    pub err_len: u64,
    /// jq CLI-style exit code (0..=255).
    pub exit_code: i32,
    /// Non-zero when `halt`/`halt_error` stopped evaluation.
    pub halted: u8,
    /// Non-zero when a runtime error occurred.
    pub had_runtime_error: u8,
    /// Non-zero when an input parse error occurred.
    pub had_parse_error: u8,
    /// Non-zero when an output error occurred.
    pub had_output_error: u8,
    /// Reserved, zeroed by the library.
    pub reserved: u64,
}

const _: () = {
    assert!(size_of::<BjEvalOptions>() == BJ_EVAL_OPTIONS_SIZE as usize);
    assert!(offset_of!(BjEvalOptions, struct_size) == 0);
    assert!(offset_of!(BjEvalOptions, flags) == 4);
    assert!(offset_of!(BjEvalOptions, indent) == 8);
    assert!(offset_of!(BjEvalOptions, reserved) == 12);

    assert!(size_of::<BjEvalInfo>() == BJ_EVAL_INFO_SIZE as usize);
    assert!(offset_of!(BjEvalInfo, out_len) == 0);
    assert!(offset_of!(BjEvalInfo, err_len) == 8);
    assert!(offset_of!(BjEvalInfo, exit_code) == 16);
    assert!(offset_of!(BjEvalInfo, halted) == 20);
    assert!(offset_of!(BjEvalInfo, had_runtime_error) == 21);
    assert!(offset_of!(BjEvalInfo, had_parse_error) == 22);
    assert!(offset_of!(BjEvalInfo, had_output_error) == 23);
    assert!(offset_of!(BjEvalInfo, reserved) == 24);
};

/// Raw C ABI declarations.
///
/// Empty byte slices must be passed as `(NULL, 0)` by callers.
pub mod ffi {
    use crate::{BjEvalInfo, BjEvalOptions};

    extern "C" {
        /// Returns the C ABI version.
        pub fn bj_abi_version() -> u32;

        /// Initializes `opts` with defaults (`struct_size = 16`, `indent = 2`).
        pub fn bj_eval_options_init(opts: *mut BjEvalOptions) -> i32;

        /// Compiles a jq filter into an immutable program handle.
        pub fn bj_program_compile(
            filter_ptr: *const u8,
            filter_len: usize,
            filename_ptr: *const u8,
            filename_len: usize,
            config_ptr: *const u8,
            config_len: usize,
            out_program: *mut u64,
            err_ptr: *mut u8,
            err_cap: usize,
            err_len: *mut u64,
        ) -> i32;

        /// Frees a program handle.
        pub fn bj_program_free(program: u64) -> i32;

        /// One-shot evaluation of a program.
        pub fn bj_program_eval(
            program: u64,
            input_ptr: *const u8,
            input_len: usize,
            opts: *const BjEvalOptions,
            out_ptr: *mut u8,
            out_cap: usize,
            err_ptr: *mut u8,
            err_cap: usize,
            info: *mut BjEvalInfo,
        ) -> i32;

        /// Creates a streaming session for a program.
        pub fn bj_session_new(
            program: u64,
            opts: *const BjEvalOptions,
            out_session: *mut u64,
        ) -> i32;

        /// Feeds input bytes into a session; `eof` is 0 or 1.
        pub fn bj_session_feed(session: u64, data_ptr: *const u8, data_len: usize, eof: u8) -> i32;

        /// Pulls available stdout bytes from a session.
        pub fn bj_session_pull_out(session: u64, buf_ptr: *mut u8, buf_cap: usize) -> i64;

        /// Pulls available stderr bytes from a session.
        pub fn bj_session_pull_err(session: u64, buf_ptr: *mut u8, buf_cap: usize) -> i64;

        /// Reads cumulative evaluation info for a session.
        pub fn bj_session_info(session: u64, info: *mut BjEvalInfo) -> i32;

        /// Returns `BJ_OK` if the session handle is valid.
        pub fn bj_session_status(session: u64) -> i32;

        /// Returns the current/final exit code, or negative `-status` on error.
        pub fn bj_session_exit_code(session: u64) -> i32;

        /// Returns 1 when the session is done, 0 otherwise (including invalid).
        pub fn bj_session_done(session: u64) -> u8;

        /// Frees a session handle.
        pub fn bj_session_free(session: u64) -> i32;
    }
}
