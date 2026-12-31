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
