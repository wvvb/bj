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
