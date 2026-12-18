//! Just enough of argparse for the tools' command lines: `--opt value`, `--opt=value`,
//! flags, repeated options and positionals. Errors exit 2, as argparse does.
use std::path::{Path, PathBuf};

pub struct Args {
    tool: String,
    opts: Vec<(String, Option<String>)>,
    pub pos: Vec<String>,
}

/// `flags` are the options that take no value; any other `--x` takes one.
pub fn parse(tool: &str, argv: &[String], flags: &[&str]) -> Args {
    let mut a = Args { tool: tool.into(), opts: Vec::new(), pos: Vec::new() };
    let mut it = argv.iter();
    while let Some(s) = it.next() {
        if let Some(stripped) = s.strip_prefix("--").filter(|_| s.len() > 2) {
            let (name, inline) = match stripped.split_once('=') {
                Some((n, v)) => (format!("--{n}"), Some(v.to_string())),
                None => (s.clone(), None),
            };
            if flags.contains(&name.as_str()) {
                a.opts.push((name, None));
            } else {
                let v = inline.or_else(|| it.next().cloned());
                if v.is_none() {
                    a.fail(&format!("argument {name}: expected one argument"));
                }
                a.opts.push((name, v));
            }
        } else {
            a.pos.push(s.clone());
        }
    }
    a
}

impl Args {
    pub fn fail(&self, msg: &str) -> ! {
        eprintln!("usage: {}\n{}: error: {msg}", self.tool, self.tool);
        std::process::exit(2)
    }
    pub fn get(&self, name: &str) -> Option<&str> {
        self.opts.iter().rev().find(|(n, _)| n == name).and_then(|(_, v)| v.as_deref())
    }
    pub fn req(&self, name: &str) -> &str {
        self.get(name).unwrap_or_else(|| self.fail(&format!("the following arguments are required: {name}")))
    }
    pub fn all(&self, name: &str) -> Vec<&str> {
        self.opts.iter().filter(|(n, _)| n == name).filter_map(|(_, v)| v.as_deref()).collect()
    }
    /// Fails on options the tool does not know (argparse's "unrecognized arguments").
    pub fn only(&self, known: &[&str]) {
        if let Some((n, _)) = self.opts.iter().find(|(n, _)| !known.contains(&n.as_str())) {
            self.fail(&format!("unrecognized arguments: {n}"));
        }
    }
    pub fn positionals(&self, n: usize, names: &str) -> &[String] {
        if self.pos.len() < n {
            self.fail(&format!("the following arguments are required: {names}"));
        }
        if self.pos.len() > n {
            self.fail(&format!("unrecognized arguments: {}", self.pos[n..].join(" ")));
        }
        &self.pos
    }
}

/// `str(pathlib.Path(p))`: no "." parts, no doubled or trailing separators; backslashes on
/// Windows. The tools print paths this way.
pub fn pystr(p: &Path) -> String {
    if !cfg!(windows) {
        let s = p.to_string_lossy();
        let parts: Vec<&str> = s.split('/').filter(|x| !x.is_empty() && *x != ".").collect();
        let out = format!("{}{}", if s.starts_with('/') { "/" } else { "" }, parts.join("/"));
        return if out.is_empty() { ".".into() } else { out };
    }
    let s = p.to_string_lossy().replace('/', "\\");
    let (prefix, rest) = match s.find(':') {
        Some(1) => s.split_at(2),
        _ => ("", s.as_str()),
    };
    let rooted = rest.starts_with('\\');
    let parts: Vec<&str> = rest.split('\\').filter(|x| !x.is_empty() && *x != ".").collect();
    let body = parts.join("\\");
    let out = format!("{prefix}{}{body}", if rooted { "\\" } else { "" });
    if out.is_empty() { ".".into() } else { out }
}

/// A file name as pathlib's globs and Path ordering see it: case-folded on Windows, as is elsewhere.
pub fn case_key(name: &str) -> String {
    if cfg!(windows) { name.to_lowercase() } else { name.to_string() }
}

/// `game / rel` with `rel` in posix form.
pub fn join(base: &Path, rel: &str) -> PathBuf {
    let mut p = base.to_path_buf();
    p.extend(rel.split('/'));
    p
}

pub fn read(p: &Path) -> Vec<u8> {
    std::fs::read(p).unwrap_or_else(|e| die(&format!("{}: {e}", pystr(p))))
}

pub fn write(p: &Path, data: &[u8]) {
    std::fs::write(p, data).unwrap_or_else(|e| die(&format!("{}: {e}", pystr(p))))
}

pub fn mkdirs(p: &Path) {
    std::fs::create_dir_all(p).unwrap_or_else(|e| die(&format!("{}: {e}", pystr(p))))
}

/// The checkout a script-relative Python tool works in (its paths hang off the script's
/// folder): the first folder up from the working directory that holds tools/<script>.
pub fn repo_root(script: &str) -> PathBuf {
    let mut d = std::env::current_dir().unwrap();
    loop {
        if join(&d.join("tools"), script).is_file() {
            return d;
        }
        if !d.pop() {
            die(&format!("run inside the repo (no tools/{script} above the working directory)"));
        }
    }
}

/// A failed run (Python's uncaught exception or SystemExit with a message): exit 1.
pub fn die(msg: &str) -> ! {
    eprintln!("{msg}");
    std::process::exit(1)
}
