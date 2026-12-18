//! A throwaway PostgreSQL for the database checks: a `postgres:16-alpine` container (the version
//! staging runs) from the local image only, named `rs-linux-pg-<tag>-<pid>`, `--rm`, published on
//! 127.0.0.1 only, no volume (its data goes with it), and a `timeout` inside so it ends by itself
//! within an hour even if the harness dies before removing it. Credentials are placeholders.
//! SQL goes through `docker exec psql`: the harness needs no database driver.

use std::process::{Command, Stdio};
use std::time::{Duration, Instant};

pub const IMAGE: &str = "postgres:16-alpine";
const USER: &str = "rinkside";
const PASSWORD: &str = "placeholder";
const DB: &str = "rinkside";

pub struct Pg {
    pub name: String,
    pub port: u16,
}

pub fn profiling() -> bool {
    std::env::var_os("RINKSIDE_PG_PROFILE").is_some()
}

fn docker(args: &[&str]) -> Result<String, String> {
    let out = Command::new("docker").args(args).stdin(Stdio::null()).output().map_err(|e| format!("docker: {e}"))?;
    if !out.status.success() {
        return Err(format!("docker {}: {}", args.first().unwrap_or(&""), String::from_utf8_lossy(&out.stderr).trim()));
    }
    Ok(String::from_utf8_lossy(&out.stdout).trim().to_string())
}

impl Pg {
    pub fn start(tag: &str) -> Result<Pg, String> {
        let name = format!("rs-linux-pg-{tag}-{}", std::process::id());
        let _ = docker(&["rm", "-f", &name]); // a leftover of this pid's own earlier run
        // RINKSIDE_PG_PROFILE: pg_stat_statements on, for `bench` to write what PostgreSQL spent its time on.
        let profile = if profiling() { " -c shared_preload_libraries=pg_stat_statements -c pg_stat_statements.track_planning=on" } else { "" };
        docker(&["run", "--rm", "-d", "--name", &name, "-p", "127.0.0.1:0:5432",
            "-e", &format!("POSTGRES_USER={USER}"), "-e", &format!("POSTGRES_PASSWORD={PASSWORD}"), "-e", &format!("POSTGRES_DB={DB}"),
            "--entrypoint", "sh", IMAGE, "-c", &format!("exec timeout 3600 docker-entrypoint.sh postgres{profile}")])?;
        // Made before anything else can fail, so the container goes with it.
        let mut pg = Pg { name, port: 0 };
        let port = docker(&["port", &pg.name, "5432"])?;
        pg.port = port.lines().next().and_then(|l| l.rsplit(':').next()).and_then(|p| p.parse().ok())
            .ok_or(format!("docker port: {port:?}"))?;
        // Ready once it answers on TCP: during initdb the server listens on its socket only.
        let deadline = Instant::now() + Duration::from_secs(60);
        while Instant::now() < deadline {
            if pg.sql("SELECT 1").as_deref() == Ok("1") {
                return Ok(pg);
            }
            std::thread::sleep(Duration::from_millis(300));
        }
        Err(format!("{}: not ready after 60 s", pg.name))
    }

    /// Npgsql's format, what `DatabaseConnectionString` holds in every slot's config.
    pub fn conn_string(&self) -> String {
        format!("Host=127.0.0.1;Port={};Username={USER};Password={PASSWORD};Database={DB}", self.port)
    }

    /// Rows as `a|b` lines (psql unaligned, tuples only).
    pub fn sql(&self, q: &str) -> Result<String, String> {
        docker(&["exec", &self.name, "psql", "-h", "127.0.0.1", "-U", USER, "-d", DB, "-v", "ON_ERROR_STOP=1", "-At", "-c", q])
    }

    /// Back to an empty database (every table, sequence and index gone).
    pub fn reset(&self) -> Result<(), String> {
        self.sql("DROP SCHEMA public CASCADE; CREATE SCHEMA public;").map(|_| ())
    }

    /// The schema as pg_dump writes it, for comparing two databases.
    pub fn schema(&self) -> Result<String, String> {
        let s = docker(&["exec", &self.name, "pg_dump", "-h", "127.0.0.1", "-U", USER, "-d", DB, "--schema-only", "--no-owner"])?;
        // pg_dump 16 writes a random \restrict key per dump; it is not schema.
        Ok(s.lines().filter(|l| !l.starts_with("\\restrict") && !l.starts_with("\\unrestrict")).collect::<Vec<_>>().join("\n"))
    }

    pub fn poll(&self, q: &str, timeout: Duration, ok: impl Fn(&str) -> bool) -> String {
        let deadline = Instant::now() + timeout;
        loop {
            let r = self.sql(q).unwrap_or_else(|e| format!("error: {e}"));
            if ok(&r) || Instant::now() >= deadline {
                return r;
            }
            std::thread::sleep(Duration::from_millis(200));
        }
    }
}

impl Drop for Pg {
    fn drop(&mut self) {
        let _ = docker(&["rm", "-f", &self.name]);
    }
}
