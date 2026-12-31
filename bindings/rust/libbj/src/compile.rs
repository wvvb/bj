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

    /// Adds a named string argument (`--arg name value`), available as `$name`
    /// and `$ARGS.named[name]`. Re-adding the same name replaces the value.
    pub fn arg(mut self, name: impl Into<String>, value: impl Into<String>) -> Self {
        let value = encode_json_string(&value.into());
        self.set_arg(name.into(), value);
        self
    }

    /// Adds a named JSON argument (`--argjson name json`). The text is embedded
    /// verbatim; it must be valid JSON. Re-adding the same name replaces the value.
    pub fn arg_json(mut self, name: impl Into<String>, json: impl Into<String>) -> Self {
        self.set_arg(name.into(), json.into());
        self
    }

    /// Adds a positional string argument, available in `$ARGS.positional`.
    pub fn positional(mut self, value: impl Into<String>) -> Self {
        self.positional.push(encode_json_string(&value.into()));
        self
    }

    /// Adds a positional JSON argument. The text is embedded verbatim; it must
    /// be valid JSON.
    pub fn positional_json(mut self, json: impl Into<String>) -> Self {
        self.positional.push(json.into());
        self
    }

    /// Adds a module search path (`-L path`).
    pub fn library_path(mut self, path: impl Into<String>) -> Self {
        self.library_paths.push(path.into());
        self
    }

    /// Sets the jq program origin passed to the library.
    pub fn jq_origin(mut self, origin: impl Into<String>) -> Self {
        self.jq_origin = Some(origin.into());
        self
    }

    /// Sets the program origin passed to the library.
    pub fn prog_origin(mut self, origin: impl Into<String>) -> Self {
        self.prog_origin = Some(origin.into());
        self
    }

    /// Sets the filename passed separately to `bj_program_compile` (not part of
    /// the config JSON). Empty means the library's `<top-level>` default.
    pub fn filename(mut self, filename: impl Into<String>) -> Self {
        self.filename = filename.into();
        self
    }

    /// Serializes the config JSON passed to `bj_program_compile`.
    pub fn config_json(&self) -> String {
        let mut out = String::from("{");
        if !self.args.is_empty() {
            out.push_str("\"args\":{");
            for (index, (name, value)) in self.args.iter().enumerate() {
                if index > 0 {
                    out.push(',');
                }
                write_json_string(&mut out, name);
                out.push(':');
                out.push_str(value);
            }
            out.push('}');
        }
        if !self.positional.is_empty() {
            if out.len() > 1 {
                out.push(',');
            }
            out.push_str("\"positional\":[");
            for (index, value) in self.positional.iter().enumerate() {
                if index > 0 {
                    out.push(',');
                }
                out.push_str(value);
            }
            out.push(']');
        }
        if !self.library_paths.is_empty() {
            if out.len() > 1 {
                out.push(',');
            }
            out.push_str("\"library_paths\":[");
            for (index, path) in self.library_paths.iter().enumerate() {
                if index > 0 {
                    out.push(',');
                }
                write_json_string(&mut out, path);
            }
            out.push(']');
        }
        if let Some(origin) = &self.jq_origin {
            if out.len() > 1 {
                out.push(',');
            }
            out.push_str("\"jq_origin\":");
            write_json_string(&mut out, origin);
        }
        if let Some(origin) = &self.prog_origin {
            if out.len() > 1 {
                out.push(',');
            }
            out.push_str("\"prog_origin\":");
            write_json_string(&mut out, origin);
        }
        out.push('}');
        out
    }

    fn set_arg(&mut self, name: String, value: String) {
        if let Some(slot) = self.args.iter_mut().find(|(existing, _)| *existing == name) {
            slot.1 = value;
        } else {
            self.args.push((name, value));
        }
    }
}

fn encode_json_string(value: &str) -> String {
    let mut out = String::new();
    write_json_string(&mut out, value);
    out
}

fn write_json_string(out: &mut String, value: &str) {
    out.push('"');
    for ch in value.chars() {
        match ch {
            '"' => out.push_str("\\\""),
            '\\' => out.push_str("\\\\"),
            '\u{0008}' => out.push_str("\\b"),
            '\u{000C}' => out.push_str("\\f"),
            '\n' => out.push_str("\\n"),
            '\r' => out.push_str("\\r"),
            '\t' => out.push_str("\\t"),
            c if (c as u32) < 0x20 => {
                let code = c as u32;
                out.push_str("\\u00");
                if let Some(hi) = char::from_digit((code >> 4) & 0x0F, 16) {
                    out.push(hi);
                }
                if let Some(lo) = char::from_digit(code & 0x0F, 16) {
                    out.push(lo);
                }
            }
            c => out.push(c),
        }
    }
    out.push('"');
}
