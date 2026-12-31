/// Options for compiling a jq program.
///
/// The builder serializes its fields into the JSON config accepted by
/// `bj_program_compile`. `arg`/`positional` values are JSON-encoded strings;
/// `arg_json`/`positional_json` values are embedded verbatim as raw JSON text.
/// Invalid raw JSON is rejected by the library at compile time with
/// [`ErrorKind::InvalidArgument`](crate::ErrorKind::InvalidArgument).
///
/// The default options encode the config `{}` and an empty filename.
#[derive(Clone, Debug, Default)]
pub struct CompileOptions {
    pub(crate) args: Vec<(String, String)>,
    pub(crate) positional: Vec<String>,
    pub(crate) library_paths: Vec<String>,
    pub(crate) jq_origin: Option<String>,
    pub(crate) prog_origin: Option<String>,
    pub(crate) filename: String,
}

impl CompileOptions {
    /// Creates empty compile options.
    pub fn new() -> Self {
        Self::default()
    }

