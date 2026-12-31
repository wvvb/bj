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

impl ErrorKind {
    /// Maps a non-zero C status code to its error kind, if known.
    pub(crate) fn from_status(status: i32) -> Option<Self> {
        match status {
            libbj_sys::BJ_ERR_INVALID_ARGUMENT => Some(Self::InvalidArgument),
            libbj_sys::BJ_ERR_INVALID_HANDLE => Some(Self::InvalidHandle),
            libbj_sys::BJ_ERR_COMPILE => Some(Self::Compile),
            libbj_sys::BJ_ERR_INTERNAL => Some(Self::Internal),
            libbj_sys::BJ_ERR_BUFFER_TOO_SMALL => Some(Self::BufferTooSmall),
            libbj_sys::BJ_ERR_BUSY => Some(Self::Busy),
            _ => None,
        }
    }
}

impl fmt::Display for ErrorKind {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        f.write_str(match self {
            Self::InvalidArgument => "invalid argument",
            Self::InvalidHandle => "invalid handle",
            Self::Compile => "compile error",
            Self::Internal => "internal error",
            Self::BufferTooSmall => "buffer too small",
            Self::Busy => "busy",
            Self::Abi => "ABI error",
        })
    }
}

/// Error returned by the safe `libbj` API.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct Error {
    /// The error category.
    pub kind: ErrorKind,
    /// Human-readable error text (jq compile/error text where available).
    pub message: String,
}

impl Error {
    /// Creates an error with an explicit kind and message.
    pub fn new(kind: ErrorKind, message: impl Into<String>) -> Self {
        Self {
            kind,
            message: message.into(),
        }
    }

    /// Returns the error kind.
    pub fn kind(&self) -> ErrorKind {
        self.kind
    }

    /// Returns the error message (compile errors carry the full jq stderr text).
    pub fn message(&self) -> &str {
        &self.message
    }

    /// Consumes the error and returns its message.
    pub fn into_message(self) -> String {
        self.message
    }

    pub(crate) fn from_status(status: i32, context: &str) -> Self {
        match ErrorKind::from_status(status) {
            Some(kind) => Self::new(kind, format!("{context}: {kind}")),
            None => Self::new(
                ErrorKind::Abi,
                format!("{context}: unexpected status {status}"),
            ),
        }
    }
}

impl fmt::Display for Error {
    fn fmt(&self, f: &mut fmt::Formatter<'_>) -> fmt::Result {
        if self.message.is_empty() {
            write!(f, "{}", self.kind)
        } else {
            f.write_str(&self.message)
        }
    }
}

impl std::error::Error for Error {}
