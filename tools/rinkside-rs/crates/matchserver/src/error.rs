//! `ApiError` and the server's catch-all: an `Api` error is answered as `{"error": message}`
//! with its status; `Internal` is Python's "any other exception" (500 "internal error").

#[derive(Debug)]
pub enum Error {
    Api(u16, String),
    Internal(String),
    /// The connection broke or timed out mid-request: no answer, the connection is dropped.
    Abort,
}

pub type Result<T> = std::result::Result<T, Error>;

pub fn api<T>(status: u16, message: impl Into<String>) -> Result<T> {
    Err(Error::Api(status, message.into()))
}

/// A Python TypeError/AttributeError/OverflowError where the Python server would crash the
/// request into a 500.
pub fn internal<T>(what: impl Into<String>) -> Result<T> {
    Err(Error::Internal(what.into()))
}

impl From<rusqlite::Error> for Error {
    fn from(e: rusqlite::Error) -> Self {
        Error::Internal(format!("sqlite: {e}"))
    }
}

impl From<std::io::Error> for Error {
    fn from(e: std::io::Error) -> Self {
        Error::Internal(format!("io: {e}"))
    }
}

/// Python's `sqlite3.IntegrityError` (a UNIQUE constraint).
pub fn is_integrity(e: &rusqlite::Error) -> bool {
    matches!(e, rusqlite::Error::SqliteFailure(f, _) if f.code == rusqlite::ErrorCode::ConstraintViolation)
}

/// `_too_many`: the 429 of a rate limit.
pub fn too_many(seconds: i64) -> Error {
    let minutes = std::cmp::max(1, (seconds + 59).div_euclid(60));
    Error::Api(429, format!("too many attempts; try again in {minutes} minute{}", if minutes > 1 { "s" } else { "" }))
}
