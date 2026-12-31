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
