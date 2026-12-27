//! Librarian puts titles onto the Shelf: the computer's side of installing with Shelf.
#![cfg_attr(windows, windows_subsystem = "windows")]
mod queue;
mod server;
mod setup;
mod usb;

use eframe::egui;
use queue::{Item, Shared, format_size};
use server::{Kind, Server};
use std::io::{IsTerminal, Write};
use std::net::{Ipv4Addr, SocketAddr};
use std::path::PathBuf;
use std::sync::Arc;
use std::sync::atomic::{AtomicBool, Ordering::Relaxed};
use std::thread::JoinHandle;
use std::time::Duration;

const USAGE: &str = "usage: librarian [--cli] [--http] [--ftp] [FILE_OR_FOLDER_OR_PRESET...]

Opens a window. With --cli it serves over USB from the terminal until the console is done,
or, with --http / --ftp, over the network until interrupted.";

fn main() -> eframe::Result {
    let (mut cli, mut kinds, mut paths) = (false, Vec::new(), Vec::new());
    for arg in std::env::args_os().skip(1) {
        match arg.to_str() {
            Some("--cli") => cli = true,
            Some("--http") => kinds.push(Kind::Http),
            Some("--ftp") => kinds.push(Kind::Ftp),
            Some("-h" | "--help") => {
                println!("{USAGE}");
                return Ok(());
            }
            _ => paths.push(PathBuf::from(arg)),
        }
    }
    // A windowed program has no console of its own on Windows: borrow the terminal's for --cli.
    #[cfg(windows)]
    if cli {
        #[link(name = "kernel32")]
        unsafe extern "system" {
            fn AttachConsole(process: u32) -> i32;
        }
        unsafe { AttachConsole(u32::MAX) };
    }
    let shared = Shared::default();
    shared.lock().print = cli;
    if cli {
        run_cli(&shared, &kinds, &paths);
        return Ok(());
    }
    #[allow(unused_mut)] // only Linux changes it
    let mut options = eframe::NativeOptions {
        viewport: egui::ViewportBuilder::default().with_inner_size([900.0, 600.0]).with_app_id("librarian"),
        ..Default::default()
    };
    // winit cannot receive dropped files on Wayland, so go through X11 wherever there is one.
    #[cfg(target_os = "linux")]
    if std::env::var_os("DISPLAY").is_some_and(|d| !d.is_empty()) {
        options.event_loop_builder = Some(Box::new(|builder| {
            winit::platform::x11::EventLoopBuilderExtX11::with_x11(builder);
        }));
    }
    eframe::run_native("Librarian", options, Box::new(move |_| Ok(Box::new(App::new(shared, kinds, paths)))))
}

/// Presets (.dbi) replace the list, everything else is added to it.
fn open(shared: &Shared, paths: &[PathBuf]) {
    let (presets, files): (Vec<PathBuf>, Vec<PathBuf>) =
        paths.iter().cloned().partition(|p| p.extension().is_some_and(|e| e.eq_ignore_ascii_case("dbi")));
    presets.iter().for_each(|p| shared.load(p));
    shared.add(&files);
}

fn serve_network(kind: Kind, shared: &Shared) -> Option<Server> {
    let address = SocketAddr::from((Ipv4Addr::UNSPECIFIED, kind.port()));
    match Server::start(kind, address, shared.clone()) {
        Ok((server, _)) => {
            shared.log(format!("Serving on {}", kind.url()));
            Some(server)
        }
        Err(e) => {
            shared.log(format!("Cannot listen on port {}: {e}", kind.port()));
            None
        }
    }
}

/// Asks on the terminal. Windows does its setup from the window.
fn offer(fix: Option<setup::Fix>) {
    let Some(fix) = fix else { return };
    if cfg!(windows) || !std::io::stdin().is_terminal() {
        eprintln!("Setup is needed. Open Librarian's window once, or see the README.");
        return;
    }
    print!("{} [y/N] ", fix.question);
    let mut answer = String::new();
    if std::io::stdout().flush().and_then(|_| std::io::stdin().read_line(&mut answer)).is_ok()
        && answer.trim().eq_ignore_ascii_case("y")
        && let Err(e) = setup::apply(&fix.script, true)
    {
        eprintln!("Setup did not finish: {e}");
    }
}

fn run_cli(shared: &Shared, kinds: &[Kind], paths: &[PathBuf]) {
    open(shared, paths);
    if shared.lock().items.is_empty() {
        eprintln!("{USAGE}");
        std::process::exit(2);
    }
    if kinds.is_empty() {
        offer(setup::usb(false));
    }
    kinds.iter().for_each(|k| offer(setup::firewall(*k)));
    let servers: Vec<_> = kinds.iter().filter_map(|k| serve_network(*k, shared)).collect();
    if !kinds.is_empty() {
        if servers.len() != kinds.len() {
            std::process::exit(1);
        }
        loop {
            std::thread::park();
        }
    }
    // Stop when the console says it is finished.
    let stop = Arc::new(AtomicBool::new(false));
    let done = stop.clone();
    let watched = shared.clone();
    std::thread::spawn(move || {
        while watched.lock().usb != "the console is finished" {
            std::thread::sleep(Duration::from_millis(50));
        }
        done.store(true, Relaxed);
    });
    usb::run(shared, &stop);
}

/// Where the list is kept between runs.
fn saved_list() -> Option<PathBuf> {
    let var = |name| std::env::var_os(name).filter(|v| !v.is_empty()).map(PathBuf::from);
    let base = var("XDG_CONFIG_HOME")
        .or_else(|| var("APPDATA"))
        .or_else(|| var("HOME").map(|h| h.join(".config")))?;
    Some(base.join("librarian").join("queue.dbi"))
}

struct App {
    shared: Shared,
    usb: Option<(Arc<AtomicBool>, JoinHandle<()>)>,
    http: Option<Server>,
    ftp: Option<Server>,
    search: String,
    selected: Option<String>,
    /// Questions waiting for an answer, each with the server to start afterwards.
    asks: Vec<(setup::Fix, Option<Kind>)>,
    /// A setup step running with administrator rights.
    fixing: Option<(JoinHandle<Result<(), String>>, Option<Kind>)>,
    offered_usb: bool,
    asks_later: std::cell::Cell<Option<setup::Fix>>,
}

enum Change {
    Remove(String),
    Move(String, isize),
}

impl App {
    fn new(shared: Shared, kinds: Vec<Kind>, paths: Vec<PathBuf>) -> App {
        if let Some(saved) = saved_list().filter(|p| p.exists()) {
            shared.load(&saved);
        }
        open(&shared, &paths);
        let mut app = App { shared, usb: None, http: None, ftp: None, search: String::new(), selected: None, asks: Vec::new(), fixing: None, offered_usb: false, asks_later: Default::default() };
        app.set_usb(true);
        kinds.into_iter().for_each(|kind| app.want_server(kind));
        app
    }

    fn start_server(&mut self, kind: Kind) {
        match kind {
            Kind::Http => self.http = serve_network(kind, &self.shared),
            Kind::Ftp => self.ftp = serve_network(kind, &self.shared),
        }
    }

    /// Asks about the firewall first, so that the system does not also ask on its own.
    fn want_server(&mut self, kind: Kind) {
        match setup::firewall(kind) {
            Some(fix) => self.asks.push((fix, Some(kind))),
            None => self.start_server(kind),
        }
    }

    fn setup_dialog(&mut self, ctx: &egui::Context) {
        if self.fixing.as_ref().is_some_and(|(thread, _)| thread.is_finished())
            && let Some((thread, then)) = self.fixing.take()
        {
            match thread.join().unwrap_or_else(|_| Err("it stopped unexpectedly".into())) {
                Ok(()) => self.shared.log("Setup done"),
                Err(e) => self.shared.log(format!("Setup did not finish: {e}. See the README to do it by hand.")),
            }
            then.into_iter().for_each(|kind| self.start_server(kind));
        }
        if let Some(fix) = self.asks_later.take() {
            self.asks.push((fix, None));
        }
        let refused = self.shared.lock().no_access;
        if !self.offered_usb && self.usb.is_some()
            && let Some(fix) = setup::usb(refused)
        {
            self.offered_usb = true;
            self.asks.push((fix, None));
        }
        if self.fixing.is_some() || self.asks.is_empty() {
            return;
        }
        let mut answer = None;
        egui::Modal::new(egui::Id::unique("setup")).show(ctx, |ui| {
            ui.set_max_width(420.0);
            ui.label(&self.asks[0].0.question);
            ui.add_space(8.0);
            ui.horizontal(|ui| {
                if ui.button("Set it up").clicked() {
                    answer = Some(true);
                }
                if ui.button("Not now").clicked() {
                    answer = Some(false);
                }
            });
        });
        let Some(yes) = answer else { return };
        let (fix, then) = self.asks.remove(0);
        if yes {
            self.fixing = Some((std::thread::spawn(move || setup::apply(&fix.script, false)), then));
        } else {
            then.into_iter().for_each(|kind| self.start_server(kind));
        }
    }

    fn set_usb(&mut self, on: bool) {
        if let Some((stop, thread)) = self.usb.take() {
            stop.store(true, Relaxed);
            let _ = thread.join();
        }
        if on {
            let stop = Arc::new(AtomicBool::new(false));
            let (shared, stopped) = (self.shared.clone(), stop.clone());
            self.usb = Some((stop, std::thread::spawn(move || usb::run(&shared, &stopped))));
        }
    }

    fn save(&mut self) {
        let mut q = self.shared.lock();
        if !std::mem::take(&mut q.dirty) {
            return;
        }
        let Some(file) = saved_list() else { return };
        let result = std::fs::create_dir_all(file.parent().unwrap_or(&file)).and_then(|_| q.save(&file));
        if let Err(e) = result {
            q.log(format!("Cannot save the list: {e}"));
        }
    }

    fn toolbar(&mut self, ui: &mut egui::Ui) {
        ui.horizontal_wrapped(|ui| {
            if ui.button("Add files").clicked() {
                let filter = ["nsp", "nsz", "xci", "xcz", "NSP", "NSZ", "XCI", "XCZ"];
                if let Some(files) = rfd::FileDialog::new().add_filter("Packages", &filter).pick_files() {
                    self.shared.add(&files);
                }
            }
            if ui.button("Add folder").clicked()
                && let Some(folders) = rfd::FileDialog::new().pick_folders() {
                    self.shared.add(&folders);
                }
            if ui.button("Clear list").clicked() {
                self.shared.lock().clear();
            }
            ui.separator();
            if ui.button("Open preset").clicked()
                && let Some(file) = rfd::FileDialog::new().add_filter("Preset", &["dbi"]).pick_file() {
                    self.shared.load(&file);
                }
            if ui.button("Save preset").clicked()
                && let Some(file) = rfd::FileDialog::new().add_filter("Preset", &["dbi"]).set_file_name("list.dbi").save_file() {
                    let mut q = self.shared.lock();
                    if let Err(e) = q.save(&file) {
                        q.log(format!("Cannot save the preset: {e}"));
                    }
                }
            ui.separator();
            let mut on = self.usb.is_some();
            if ui.toggle_value(&mut on, "USB").changed() {
                self.set_usb(on);
            }
            for (kind, label) in [(Kind::Http, "HTTP server"), (Kind::Ftp, "FTP server")] {
                let mut on = match kind { Kind::Http => self.http.is_some(), Kind::Ftp => self.ftp.is_some() };
                let hint = "Lets anyone on your network download the ticked packages";
                if ui.toggle_value(&mut on, label).on_hover_text(hint).changed() {
                    match (on, kind) {
                        (true, _) => self.want_server(kind),
                        (false, Kind::Http) => self.http = None,
                        (false, Kind::Ftp) => self.ftp = None,
                    }
                }
            }
        });
    }

    fn status(&self, ui: &mut egui::Ui) {
        let q = self.shared.lock();
        ui.horizontal_wrapped(|ui| {
            ui.label(format!("USB: {}", if self.usb.is_some() { q.usb.as_str() } else { "off" }));
            if let Some((sd, nand)) = q.free {
                ui.separator();
                ui.label(format!("Console free: SD {}, system {}", format_size(sd), format_size(nand)));
            }
            for (kind, server) in [(Kind::Http, &self.http), (Kind::Ftp, &self.ftp)] {
                if server.is_some() {
                    ui.separator();
                    ui.monospace(kind.url());
                }
            }
        });
        if q.no_access {
            let refused = ui.button("Set up USB access").clicked();
            if refused && let Some(fix) = setup::usb(true) {
                self.asks_later.set(Some(fix));
            }
        }

        // Over the packages the console has started on or been told to take.
        let active: Vec<&Item> = q.offered().filter(|i| q.current.is_some() && i.sent > 0 || q.current.as_ref() == Some(&i.name)).collect();
        if !active.is_empty() {
            let total: u64 = q.offered().map(|i| i.size).sum();
            let sent: u64 = q.offered().map(|i| i.sent).sum();
            let speed = q.bytes_per_second();
            let mut text = format!("{} of {}", format_size(sent), format_size(total));
            if speed > 0.0 {
                let left = (total.saturating_sub(sent) as f64 / speed) as u64;
                text += &format!(", {}/s, {}m {:02}s left", format_size(speed as u64), left / 60, left % 60);
            }
            ui.add(egui::ProgressBar::new(sent as f32 / total.max(1) as f32).text(text));
        }
        egui::ScrollArea::vertical().id_salt("log").stick_to_bottom(true).auto_shrink(false).show(ui, |ui| {
            for line in &q.log {
                ui.label(line);
            }
        });
    }

    fn list(&mut self, ui: &mut egui::Ui) {
        let mut q = self.shared.lock();
        if q.items.is_empty() {
            ui.centered_and_justified(|ui| ui.label("Drop NSP, NSZ, XCI or XCZ files and folders here."));
            return;
        }
        let ticked = q.offered().count();
        let ticked_size: u64 = q.offered().map(|i| i.size).sum();
        let mut change = None;
        let mut touched = false;
        ui.horizontal(|ui| {
            let mut all = q.items.iter().all(|i| i.checked);
            if ui.checkbox(&mut all, format!("{ticked} of {} ticked, {}", q.items.len(), format_size(ticked_size))).changed() {
                q.items.iter_mut().for_each(|i| i.checked = all);
                touched = true;
            }
            ui.separator();
            ui.add(egui::TextEdit::singleline(&mut self.search).hint_text("Search").desired_width(160.0));
            if ui.button("Sort by name").clicked() {
                q.items.sort_by_key(|i| i.name.to_lowercase());
                touched = true;
            }
            if ui.button("Sort by size").clicked() {
                q.items.sort_by_key(|i| i.size);
                touched = true;
            }
        });
        ui.separator();
        let needle = self.search.to_lowercase();
        let shown: Vec<usize> = (0..q.items.len()).filter(|&i| q.items[i].name.to_lowercase().contains(&needle)).collect();
        let height = ui.spacing().interact_size.y;
        egui::ScrollArea::vertical().auto_shrink(false).show_rows(ui, height, shown.len(), |ui, rows| {
            for &index in &shown[rows] {
                let current = q.current.as_deref() == Some(q.items[index].name.as_str());
                let item = &mut q.items[index];
                ui.push_id(index, |ui| {
                    ui.horizontal(|ui| {
                        touched |= ui.checkbox(&mut item.checked, "").changed();
                        ui.with_layout(egui::Layout::right_to_left(egui::Align::Center), |ui| {
                            if ui.small_button("×").on_hover_text("Remove from the list").clicked() {
                                change = Some(Change::Remove(item.name.clone()));
                            }
                            if ui.small_button("⬇").on_hover_text("Move down").clicked() {
                                change = Some(Change::Move(item.name.clone(), 1));
                            }
                            if ui.small_button("⬆").on_hover_text("Move up").clicked() {
                                change = Some(Change::Move(item.name.clone(), -1));
                            }
                            ui.label(format_size(item.size));
                            if let Some(text) = item.result.as_ref().or(item.error.as_ref()) {
                                let good = item.result.as_deref() == Some("Installed.");
                                let color = if good { egui::Color32::GREEN } else { ui.visuals().error_fg_color };
                                ui.colored_label(color, text);
                            } else if item.done() {
                                ui.label("Sent");
                            } else if item.sent > 0 && (current || item.sent >= 0x10000) {
                                let part = item.sent as f32 / item.size.max(1) as f32;
                                ui.add(egui::ProgressBar::new(part).desired_width(120.0).show_percentage());
                            }
                            ui.with_layout(egui::Layout::left_to_right(egui::Align::Center), |ui| {
                                let picked = self.selected.as_deref() == Some(item.name.as_str());
                                let label = egui::Button::selectable(picked, &item.name).truncate();
                                if ui.add(label).on_hover_text(item.path.display().to_string()).clicked() {
                                    self.selected = Some(item.name.clone());
                                }
                            });
                        });
                    });
                });
            }
        });
        if ui.input(|i| i.key_pressed(egui::Key::Delete)) && !ui.ctx().egui_wants_keyboard_input() {
            change = self.selected.take().map(Change::Remove);
        }
        match change {
            Some(Change::Remove(name)) => q.items.retain(|i| i.name != name),
            Some(Change::Move(name, by)) => {
                if let Some(at) = q.items.iter().position(|i| i.name == name) {
                    let to = at.saturating_add_signed(by).min(q.items.len() - 1);
                    q.items.swap(at, to);
                }
            }
            None => q.dirty |= touched,
        }
        if ui.input(|i| i.pointer.any_released() || i.key_released(egui::Key::Delete)) {
            q.dirty = true;
        }
    }
}

impl eframe::App for App {
    fn ui(&mut self, ui: &mut egui::Ui, _: &mut eframe::Frame) {
        let dropped: Vec<PathBuf> = ui.input(|i| i.raw.dropped_files.iter().map(|f| f.path().to_path_buf()).collect());
        if !dropped.is_empty() {
            open(&self.shared, &dropped);
        }
        egui::Panel::top("toolbar").show(ui, |ui| self.toolbar(ui));
        egui::Panel::bottom("status").resizable(true).default_size(170.0).show(ui, |ui| self.status(ui));
        egui::CentralPanel::default().show(ui, |ui| self.list(ui));
        self.setup_dialog(ui.ctx());
        self.save();
        // The servers change things on their own threads.
        ui.ctx().request_repaint_after(Duration::from_millis(250));
    }

    fn on_exit(&mut self, _: Option<&eframe::glow::Context>) {
        self.shared.lock().dirty = true;
        self.save();
        self.set_usb(false);
    }
}
