//! The packages on offer, how much of each was sent, and the log. Shared by the window and every server.
use serde_json::{Value, json};
use std::collections::{BTreeMap, VecDeque};
use std::fs;
use std::io;
use std::path::{Path, PathBuf};
use std::sync::{Arc, Mutex, MutexGuard};
use std::time::{Duration, Instant};

const SPEED_WINDOW: Duration = Duration::from_secs(5);
const LOG_LINES: usize = 1000;

pub struct Item {
    pub name: String,
    pub path: PathBuf,
    pub size: u64,
    pub checked: bool,
    /// Byte ranges the console already received, start to end. It reads some of them twice.
    ranges: BTreeMap<u64, u64>,
    pub sent: u64,
    pub error: Option<String>,
    /// What the console said after installing it.
    pub result: Option<String>,
}

impl Item {
    fn add_range(&mut self, start: u64, end: u64) -> u64 {
        let end = end.min(self.size);
        if start >= end {
            return 0;
        }
        let (mut from, mut to, mut known) = (start, end, 0);
        while let Some((&s, &e)) = self.ranges.range(..=to).next_back() {
            if e < from {
                break;
            }
            self.ranges.remove(&s);
            known += e - s;
            from = from.min(s);
            to = to.max(e);
        }
        self.ranges.insert(from, to);
        let new = (to - from) - known;
        self.sent += new;
        new
    }

    /// The console skips padding and a few tables, so the last bytes may never be asked for.
    pub fn done(&self) -> bool {
        self.sent > 0 && self.sent as f64 >= self.size as f64 * 0.99
    }
}

#[derive(Default)]
pub struct Queue {
    pub items: Vec<Item>,
    pub log: VecDeque<String>,
    pub current: Option<String>,
    pub usb: String,
    pub no_access: bool,
    /// Free bytes on the console's SD card and system memory, once it has said so.
    pub free: Option<(u64, u64)>,
    /// The list changed since it was last saved.
    pub dirty: bool,
    /// Print the log too (no window).
    pub print: bool,
    moved: VecDeque<(Instant, u64)>,
}

#[derive(Clone, Default)]
pub struct Shared(Arc<Mutex<Queue>>);

impl Shared {
    pub fn lock(&self) -> MutexGuard<'_, Queue> {
        self.0.lock().unwrap_or_else(|e| e.into_inner())
    }

    pub fn log(&self, line: impl Into<String>) {
        self.lock().log(line);
    }

    /// Adds packages; folders are searched with everything below them.
    pub fn add(&self, paths: &[PathBuf]) {
        for path in paths {
            let mut found = Vec::new();
            if path.is_dir() {
                self.search(path, &mut found);
                found.sort();
                if found.is_empty() {
                    self.log(format!("No packages in {}", path.display()));
                }
            } else if is_package(path) {
                found.push(path.clone());
            } else {
                self.log(format!("Not an NSP, NSZ, XCI or XCZ: {}", path.display()));
            }
            for file in found {
                self.add_file(file);
            }
        }
    }

    fn search(&self, dir: &Path, found: &mut Vec<PathBuf>) {
        let entries = match fs::read_dir(dir) {
            Ok(entries) => entries,
            Err(e) => return self.log(format!("Cannot open {}: {e}", dir.display())),
        };
        for entry in entries.flatten() {
            let path = entry.path();
            // Links to folders are not followed: they can lead back up.
            if entry.file_type().is_ok_and(|t| t.is_dir()) {
                self.search(&path, found);
            } else if is_package(&path) && path.is_file() {
                found.push(path);
            }
        }
    }

    /// A saved file that is not there now, say on an unplugged drive, stays in the list.
    fn keep_missing(&self, path: &Path, before: usize) {
        let mut q = self.lock();
        let name = path.file_name().unwrap_or_default().to_string_lossy().into_owned();
        if q.items.len() == before && is_package(path) && !path.exists() && q.find(&name).is_none() {
            q.items.push(Item { name, path: path.to_owned(), size: 0, checked: true, ranges: BTreeMap::new(), sent: 0, error: Some("File not found".into()), result: None });
        }
    }

    fn add_file(&self, path: PathBuf) {
        let path = std::path::absolute(&path).unwrap_or(path);
        let size = match fs::metadata(&path) {
            Ok(m) => m.len(),
            Err(e) => return self.log(format!("Cannot open {}: {e}", path.display())),
        };
        let name = path.file_name().unwrap_or_default().to_string_lossy().into_owned();
        let mut q = self.lock();
        if name.contains(['\n', '\r']) {
            return q.log(format!("Skipped, line break in the name: {name:?}"));
        }
        // The console asks for files by name alone, so a second one could not be told apart.
        if let Some(old) = q.find(&name) {
            if old.path == path {
                (old.size, old.error) = (size, None);  // it may have been missing until now
            } else {
                let line = format!("Skipped, same name as {}: {}", old.path.display(), path.display());
                q.log(line);
            }
            return;
        }
        q.items.push(Item { name, path, size, checked: true, ranges: BTreeMap::new(), sent: 0, error: None, result: None });
        q.dirty = true;
    }

    /// Opens a package for a server. The reason of a failure ends up on its row.
    pub fn open(&self, name: &str) -> io::Result<fs::File> {
        let path = self.lock().find(name).map(|i| i.path.clone());
        let file = match path {
            Some(path) => fs::File::open(path),
            None => Err(io::Error::new(io::ErrorKind::NotFound, "not in the list")),
        };
        let mut q = self.lock();
        match &file {
            Err(e) => {
                q.log(format!("Cannot read {name}: {e}"));
                if let Some(item) = q.find(name) {
                    item.error = Some(e.to_string());
                }
            }
            Ok(_) => {
                if let Some(item) = q.find(name) {
                    item.error = None;
                }
            }
        }
        file
    }

    pub fn sent(&self, name: &str, offset: u64, n: u64) {
        let mut q = self.lock();
        let Some(item) = q.find(name) else { return };
        let was_done = item.done();
        let new = item.add_range(offset, offset + n);
        let done = item.done() && !was_done;
        // Listing a package reads its header only. That is not a transfer yet.
        if n >= 0x10000 && q.current.as_deref() != Some(name) {
            q.log(format!("Sending {name}"));
            q.current = Some(name.to_owned());
        }
        if done {
            q.log(format!("Sent {name}"));
        }
        let now = Instant::now();
        q.moved.push_back((now, new));
        while q.moved.front().is_some_and(|(t, _)| now - *t > SPEED_WINDOW) {
            q.moved.pop_front();
        }
    }

    /// Shelf's report: "sd free\nsystem free\npackage name\nwhat happened", the last two empty before installing.
    pub fn report(&self, text: &str) {
        let mut lines = text.splitn(4, '\n');
        let mut next = || lines.next().unwrap_or_default();
        let (sd, nand, name, result) = (next(), next(), next(), next());
        let mut q = self.lock();
        if let (Ok(sd), Ok(nand)) = (sd.parse(), nand.parse()) {
            q.free = Some((sd, nand));
        }
        if let Some(item) = q.find(name) {
            item.result = Some(result.to_owned());
            q.log(format!("{name}: {result}"));
        }
    }

    /// Replaces the list by one saved here or by dbibackend-qt.
    pub fn load(&self, file: &Path) {
        let preset = fs::read(file).map_err(|e| e.to_string())
            .and_then(|b| serde_json::from_slice::<Value>(&b).map_err(|e| e.to_string()));
        let preset = match preset {
            Ok(p) if p["files"].is_array() => p,
            Ok(_) => return self.log(format!("{} is not a preset", file.display())),
            Err(e) => return self.log(format!("Cannot open {}: {e}", file.display())),
        };
        self.lock().clear();
        for entry in preset["files"].as_array().into_iter().flatten() {
            let Some(path) = entry["path"].as_str().map(PathBuf::from) else { continue };
            let before = self.lock().items.len();
            self.add(std::slice::from_ref(&path));
            self.keep_missing(&path, before);
            if entry["checked"] == json!(false) {
                self.lock().items[before..].iter_mut().for_each(|i| i.checked = false);
            }
        }
    }
}

impl Queue {
    pub fn log(&mut self, line: impl Into<String>) {
        let line = line.into();
        if self.print {
            println!("{line}");
        }
        if self.log.len() == LOG_LINES {
            self.log.pop_front();
        }
        self.log.push_back(line);
    }

    pub fn find(&mut self, name: &str) -> Option<&mut Item> {
        self.items.iter_mut().find(|i| i.name == name)
    }

    /// What a console is offered, in order.
    pub fn offered(&self) -> impl Iterator<Item = &Item> {
        self.items.iter().filter(|i| i.checked && i.size > 0) // a missing file has no size
    }

    pub fn clear(&mut self) {
        self.items.clear();
        self.current = None;
        self.dirty = true;
    }

    pub fn bytes_per_second(&self) -> f64 {
        let now = Instant::now();
        let recent = self.moved.iter().filter(|(t, _)| now - *t <= SPEED_WINDOW);
        let (mut bytes, mut start) = (0, now);
        for (t, n) in recent {
            bytes += n;
            start = start.min(*t);
        }
        bytes as f64 / (now - start).as_secs_f64().max(1.0)
    }

    pub fn save(&self, file: &Path) -> io::Result<()> {
        let files: Vec<Value> = self.items.iter()
            .map(|i| json!({"name": i.name, "path": i.path.to_string_lossy(), "checked": i.checked, "folder": null, "target": 0}))
            .collect();
        let name = file.file_stem().unwrap_or_default().to_string_lossy();
        fs::write(file, serde_json::to_vec_pretty(&json!({"name": name, "files": files}))?)
    }
}

fn is_package(path: &Path) -> bool {
    let ext = path.extension().unwrap_or_default().to_string_lossy().to_ascii_lowercase();
    matches!(ext.as_str(), "nsp" | "nsz" | "xci" | "xcz")
}

pub fn format_size(n: u64) -> String {
    let mut value = n as f64;
    for unit in ["B", "KB", "MB"] {
        if value < 1024.0 {
            return if unit == "B" { format!("{n} B") } else { format!("{value:.1} {unit}") };
        }
        value /= 1024.0;
    }
    format!("{value:.2} GB")
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn counts_every_byte_once() {
        let mut item = Item {
            name: "a.nsp".into(), path: "a.nsp".into(), size: 100, checked: true,
            ranges: BTreeMap::new(), sent: 0, error: None, result: None,
        };
        assert_eq!(item.add_range(0, 10), 10);
        assert_eq!(item.add_range(20, 30), 10);
        assert_eq!(item.add_range(50, 60), 10);
        assert_eq!(item.add_range(5, 25), 10); // joins the first two
        assert_eq!(item.add_range(0, 30), 0);
        assert_eq!(item.add_range(30, 200), 60); // the rest, cut at the end of the file
        assert_eq!((item.sent, item.ranges.len()), (100, 1));
    }

    #[test]
    fn presets_and_folders() {
        let dir = std::env::temp_dir().join(format!("librarian-queue-{}", std::process::id()));
        fs::create_dir_all(dir.join("deep/er")).unwrap();
        for f in ["b.nsp", "deep/er/a.XCZ", "deep/b.nsp", "notes.txt"] {
            fs::write(dir.join(f), f).unwrap();
        }
        let shared = Shared::default();
        shared.add(std::slice::from_ref(&dir));
        shared.lock().items[1].checked = false;
        let names = |s: &Shared| s.lock().items.iter().map(|i| (i.name.clone(), i.checked)).collect::<Vec<_>>();
        let expected = [("b.nsp".to_owned(), true), ("a.XCZ".to_owned(), false)]; // the second b.nsp is refused
        assert_eq!(names(&shared), expected);
        shared.lock().save(&dir.join("list.dbi")).unwrap();
        let loaded = Shared::default();
        loaded.load(&dir.join("list.dbi"));
        assert_eq!(names(&loaded), expected);
        fs::rename(dir.join("b.nsp"), dir.join("away")).unwrap(); // a drive that is not plugged in
        loaded.load(&dir.join("list.dbi"));
        assert_eq!(names(&loaded), expected);
        assert_eq!(loaded.lock().offered().count(), 0); // b is missing, a is unticked
        fs::rename(dir.join("away"), dir.join("b.nsp")).unwrap();
        loaded.add(std::slice::from_ref(&dir.join("b.nsp")));
        assert_eq!(loaded.lock().offered().count(), 1);
        loaded.load(&dir.join("b.nsp")); // not a preset: the list stays
        assert_eq!(names(&loaded), expected);
        fs::remove_dir_all(dir).unwrap();
    }
}
