use libbj_sys::BjEvalOptions;

/// Options controlling evaluation and session behavior.
///
/// The default uses pretty-printed output with an indent of 2 spaces and no
/// flags. Builder methods consume and return `Self`, so they can be chained.
///
/// Precedence rules are enforced by the underlying library:
/// - [`compact`](Self::compact) wins over [`tab`](Self::tab) and pretty
///   indentation.
/// - [`no_color`](Self::no_color) wins over [`color`](Self::color).
/// - When color is enabled, `JQ_COLORS` from the process environment is read
///   by the library.
/// - `indent` is only meaningful for pretty-printed spaces (not compact/tab).
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct EvalOptions {
    flags: u32,
    indent: i32,
}

impl Default for EvalOptions {
    fn default() -> Self {
        Self {
            flags: 0,
            indent: 2,
        }
    }
}

impl EvalOptions {
    /// Creates options with the defaults (pretty output, indent 2).
    pub fn new() -> Self {
        Self::default()
    }

    /// Enables compact output (`-c`).
    pub fn compact(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_COMPACT;
        self
    }

    /// Enables tab indentation (`--tab`).
    pub fn tab(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_TAB;
        self
    }

    /// Sets the pretty-print indentation width in spaces.
    ///
    /// Values above 7 are clamped to 7 (the maximum supported by jq).
    pub fn indent(mut self, indent: u8) -> Self {
        self.indent = i32::from(if indent > 7 { 7 } else { indent });
        self
    }

    /// Sets the pretty-print indentation width, clamping to `0..=7`.
    pub fn with_indent(mut self, indent: i32) -> Self {
        self.indent = indent.clamp(0, 7);
        self
    }

    /// Sorts object keys on output (`-S`).
    pub fn sort_keys(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_SORT_KEYS;
        self
    }

    /// Escapes non-ASCII output as `\uXXXX` (`-a`).
    pub fn ascii(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_ASCII;
        self
    }

    /// Outputs strings without JSON quotes/escapes (`-r`).
    pub fn raw(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_RAW;
        self
    }

    /// Outputs without newline separators; implies raw output (`-j`).
    pub fn join(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_JOIN;
        self
    }

    /// Raw output separated by NUL bytes (`--raw-output0`).
    pub fn raw_output0(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_RAW0;
        self
    }

    /// Reads all inputs into an array (`-s`).
    pub fn slurp(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_SLURP;
        self
    }

    /// Reads each input line as a string (`-R`).
    pub fn raw_input(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_RAW_INPUT;
        self
    }

    /// Runs the filter once with `null` input (`-n`).
    pub fn null_input(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_NULL_INPUT;
        self
    }

    /// Parses and emits JSON text sequences (`--seq`).
    pub fn seq(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_SEQ;
        self
    }

    /// Parses input in streaming mode (`--stream`).
    pub fn stream(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_STREAM;
        self
    }

    /// Streaming mode that reports parse errors as arrays (`--stream-errors`).
    pub fn stream_errors(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_STREAM_ERRORS;
        self
    }

    /// Enables colored output (`-C`).
    pub fn color(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_COLOR;
        self
    }

    /// Disables colored output (`-M`); wins over [`color`](Self::color).
    pub fn no_color(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_NO_COLOR;
        self
    }

    /// Uses output-dependent exit codes (`-e`).
    pub fn exit_status(mut self) -> Self {
        self.flags |= libbj_sys::BJ_EVAL_EXIT_STATUS;
        self
    }

    pub(crate) fn is_null_input(&self) -> bool {
        self.flags & libbj_sys::BJ_EVAL_NULL_INPUT != 0
    }

    pub(crate) fn to_sys(self) -> BjEvalOptions {
        BjEvalOptions {
            struct_size: libbj_sys::BJ_EVAL_OPTIONS_SIZE,
            flags: self.flags,
            indent: self.indent,
            reserved: 0,
        }
    }
}
