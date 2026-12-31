use std::fmt;

/// Kinds of errors reported by the libbj C ABI.
#[derive(Clone, Copy, Debug, PartialEq, Eq, Hash)]
pub enum ErrorKind {
    /// `BJ_ERR_INVALID_ARGUMENT`: an argument or config value was rejected.
    InvalidArgument,
    /// `BJ_ERR_INVALID_HANDLE`: a program/session handle was not valid.
    InvalidHandle,
    /// `BJ_ERR_COMPILE`: the filter failed to compile.
    Compile,
    /// `BJ_ERR_INTERNAL`: internal library failure.
    Internal,
    /// `BJ_ERR_BUFFER_TOO_SMALL`: output/stderr buffer was truncated.
    BufferTooSmall,
    /// `BJ_ERR_BUSY`: the handle is already in use.
    Busy,
    /// An unexpected or unknown ABI status was returned.
    Abi,
}

