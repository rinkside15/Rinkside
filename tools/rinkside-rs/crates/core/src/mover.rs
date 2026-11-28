//! Moving the game to another folder (the Install page's "Move to another
//! folder"). On the same drive the folder is renamed, at once; across drives
//! every file is copied (counting bytes for the progress line), then the old
//! folder is deleted. A copy that fails leaves the old folder as it was and
//! removes what it had copied.

use std::fs;
use std::path::{Path, PathBuf};
use std::sync::atomic::{AtomicU64, Ordering};

/// Where the game goes when the player picks `chosen`: that folder itself if
/// it is empty or new, else a folder in it named like the current one
/// (D:\Games -> D:\Games\NHL Legacy).
pub fn target_for(from: &Path, chosen: &Path) -> PathBuf {
    let empty = fs::read_dir(chosen).map(|mut d| d.next().is_none()).unwrap_or(true);
    if empty {
        chosen.to_path_buf()
    } else {
        chosen.join(from.file_name().unwrap_or_else(|| "NHL Legacy".as_ref()))
    }
}

/// Whether `path` is `dir` or inside it. `path` need not exist yet: the part
/// of it that does is resolved (links, case, short names), the rest added.
fn inside(path: &Path, dir: &Path) -> bool {
    let Ok(dir) = dir.canonicalize() else { return false };
    let mut existing = path;
    let mut rest = Vec::new();
    loop {
        if let Ok(resolved) = existing.canonicalize() {
            return rest.iter().rev().fold(resolved, |p, name| p.join(name)).starts_with(&dir);
        }
        match (existing.file_name(), existing.parent()) {
            (Some(name), Some(parent)) => {
                rest.push(name);
                existing = parent;
            }
            _ => return false,
        }
    }
}

/// Moves the folder `from` to `to` (see target_for). `done` / `total` count
/// bytes while copying. Returns the folder the game is in now, and a note
/// when the old folder could not be deleted after the copy.
pub fn move_install(
    from: &Path,
    to: &Path,
    done: &AtomicU64,
    total: &AtomicU64,
) -> Result<(PathBuf, String), String> {
    done.store(0, Ordering::Relaxed);
    total.store(0, Ordering::Relaxed);
    if !from.is_dir() {
        return Err(format!("{} is not there", from.display()));
    }
    if to.exists() && fs::read_dir(to).map(|mut d| d.next().is_some()).unwrap_or(true) {
        return Err(format!("{} is not empty", to.display()));
    }
    let parent = to.parent().ok_or("pick a folder, not a drive")?;
    if inside(to, from) {
        return Err("pick a folder outside the game's own".into());
    }
    fs::create_dir_all(parent).map_err(|e| format!("can't make {}: {e}", parent.display()))?;
    if to.exists() {
        let _ = fs::remove_dir(to); // empty: rename needs it gone
    }
    if fs::rename(from, to).is_ok() {
        return Ok((to.to_path_buf(), String::new()));
    }
    copy_then_delete(from, to, done, total)
}

/// Another drive: every file copied, then the old folder deleted.
fn copy_then_delete(
    from: &Path,
    to: &Path,
    done: &AtomicU64,
    total: &AtomicU64,
) -> Result<(PathBuf, String), String> {
    let mut files = Vec::new();
    list(from, &mut files).map_err(|e| format!("reading the game folder: {e}"))?;
    total.store(files.iter().map(|(_, len)| len).sum(), Ordering::Relaxed);
    let copied = (|| -> Result<(), String> {
        for (path, len) in &files {
            let rel = path.strip_prefix(from).unwrap();
            let dst = to.join(rel);
            if let Some(dir) = dst.parent() {
                fs::create_dir_all(dir).map_err(|e| format!("can't make {}: {e}", dir.display()))?;
            }
            fs::copy(path, &dst).map_err(|e| format!("copying {}: {e}", rel.display()))?;
            done.fetch_add(*len, Ordering::Relaxed);
        }
        Ok(())
    })();
    if let Err(e) = copied {
        let _ = fs::remove_dir_all(to);
        return Err(e);
    }
    let note = match fs::remove_dir_all(from) {
        Ok(()) => String::new(),
        Err(e) => format!("the old folder couldn't be deleted ({e}); delete {} yourself", from.display()),
    };
    Ok((to.to_path_buf(), note))
}

/// Every file under `dir` with its size.
fn list(dir: &Path, out: &mut Vec<(PathBuf, u64)>) -> std::io::Result<()> {
    for entry in fs::read_dir(dir)? {
        let entry = entry?;
        let kind = entry.file_type()?;
        if kind.is_dir() {
            list(&entry.path(), out)?;
        } else {
            out.push((entry.path(), entry.metadata()?.len()));
        }
    }
    Ok(())
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn moves_a_folder_and_keeps_its_files() {
        let root = std::env::temp_dir().join(format!("rinkside-mover-{}", std::process::id()));
        let _ = fs::remove_dir_all(&root);
        let from = root.join("NHL Legacy");
        fs::create_dir_all(from.join("game/_mods")).unwrap();
        fs::write(from.join("nhllegacy.exe"), b"exe").unwrap();
        fs::write(from.join("game/_mods/a.bin"), b"abc").unwrap();
        let chosen = root.join("Games");
        fs::create_dir_all(chosen.join("other")).unwrap(); // not empty: goes into Games\NHL Legacy
        let to = target_for(&from, &chosen);
        assert_eq!(to, chosen.join("NHL Legacy"));
        let (done, total) = (AtomicU64::new(0), AtomicU64::new(0));
        assert_eq!(move_install(&from, &to, &done, &total).unwrap(), (to.clone(), String::new()));
        assert!(!from.exists());
        assert_eq!(fs::read(to.join("game/_mods/a.bin")).unwrap(), b"abc");
        // into itself: refused
        assert!(move_install(&to, &to.join("sub"), &done, &total).is_err());
        // the copy a move to another drive makes
        let other = root.join("Other drive");
        assert_eq!(copy_then_delete(&to, &other, &done, &total).unwrap(), (other.clone(), String::new()));
        assert!(!to.exists());
        assert_eq!(fs::read(other.join("nhllegacy.exe")).unwrap(), b"exe");
        assert_eq!((done.load(Ordering::Relaxed), total.load(Ordering::Relaxed)), (6, 6));
        let _ = fs::remove_dir_all(&root);
    }
}
