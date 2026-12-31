//! Safe Rust bindings for the `libbj` C ABI (Blood jq 1.8.2 engine).
//!
//! Compile a jq filter once with [`Program`], then evaluate it one-shot with
//! [`Program::eval`] or incrementally with [`Program::session`].
//!
//! ```no_run
//! use libbj::{CompileOptions, EvalOptions, Program};
//!
//! fn main() -> Result<(), libbj::Error> {
//!     let program = Program::compile_with(
//!         "[$name, .[] | . * 2]",
//!         &CompileOptions::default().arg("name", "demo"),
//!     )?;
//!     let out = program.eval_str("[1, 2, 3]", &EvalOptions::default().compact())?;
//!     assert_eq!(out.exit_code, 0);
//!     print!("{}", out.stdout_lossy());
//!     Ok(())
//! }
//! ```
//!
//! The native archive is located via `LIBBJ_LIB_DIR` or
//! `<repo_root>/target/libbj`; see the crate README for build and linking
//! details. `cargo check` works before the archive exists.

mod compile;
mod error;
mod options;
mod program;
mod session;

pub use compile::CompileOptions;
pub use error::{Error, ErrorKind};
pub use options::EvalOptions;
pub use program::{EvalOutput, Program};
pub use session::{EvalInfo, Session};

/// Returns the C ABI version reported by `bj_abi_version`.
pub fn abi_version() -> u32 {
    // SAFETY: `bj_abi_version` takes no arguments and has no preconditions.
    unsafe { libbj_sys::ffi::bj_abi_version() }
}
