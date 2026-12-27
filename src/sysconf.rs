//! The kernel's settings: what /proc/settings shows and changes.
//!
//! Reading /proc/settings lists them as name=value lines. Writing
//! name=value lines to it changes them: each is checked, applied at once,
//! and kept in /system.cfg (saved on the RDX disk like any file), which is
//! read again at boot. A few names are actions, done but not kept:
//!
//!   net.mode=dhcp|fixed        how the address is got
//!   net.address, net.mask, net.gateway, net.dns   the fixed address
//!   net.renew=1                (action) ask DHCP for an address again
//!   input.repeat_delay=MS      how long a key is held before it repeats (200-1000)
//!   input.repeat_rate=N        then how many times a second (2-30)
//!   input.pointer_speed=PCT    how far a mouse moves the pointer (25-400 %)
//!   clock.zone=MINUTES         the time zone, minutes east of UTC (-720 to 840)
//!   clock.set=SECONDS          (action) set the time, seconds since 1970 UTC
//!   input.layout=NAME          the keyboard layout (/proc/layouts lists them)
//!   input.layouts=NAME,NAME    those Super+Space goes through
//!   display.mode=WxH|auto      the screen mode from the next boot on (see
//!                              /proc/displaymodes); kept on the RDX disk too
//!   sound.volume=0-100         how loud everything is
//!   sound.muted=0|1            silence, keeping the volume
//!   sound.programs=music:80,browser:50m   volumes of single programs (m: muted)
//!   sound.program=music:80     (action) change one of them
//!   sound.microphone=0|1       may programs hear the microphone?
//!   disk.eject=1               (action) save, then stop using the USB RDX disk
//!
//! Writes are all or nothing: if any line is wrong, nothing changes.

use alloc::string::{String, ToString};
use alloc::vec::Vec;

use crate::net::{self, Ip};
use crate::sync::IrqLock;
use crate::{clock, display, fs, keyboard, serial};

/// Where the settings are kept (a filesystem key: no leading slash).
const FILE: &str = "system.cfg";

/// The names that can be set, and their values before anything is set.
const DEFAULTS: &[(&str, &str)] = &[
    ("net.mode", "dhcp"),
    ("net.address", ""),
    ("net.mask", "255.255.255.0"),
    ("net.gateway", ""),
    ("net.dns", ""),
    ("input.repeat_delay", "400"),
    ("input.repeat_rate", "25"),
    ("input.pointer_speed", "100"),
    ("clock.zone", "0"),
    ("input.layout", "us"),
    ("input.layouts", "us"),
    ("display.mode", "auto"),
    ("sound.volume", "70"),
    ("sound.muted", "0"),
    ("sound.programs", ""),
    ("sound.microphone", "1"),
];

/// Names that are actions rather than settings.
const ACTIONS: &[&str] = &["sound.program", "net.renew", "clock.set", "disk.eject", "disk.check", "disk.repair"];

static VALUES: IrqLock<Vec<(String, String)>> = IrqLock::new(Vec::new());

fn current() -> Vec<(String, String)> {
    let mut values = VALUES.lock().clone();
    if values.is_empty() {
        values = DEFAULTS.iter().map(|&(n, v)| (n.to_string(), v.to_string())).collect();
    }
    values
}

fn get<'a>(values: &'a [(String, String)], name: &str) -> &'a str {
    values.iter().find(|(n, _)| n == name).map(|(_, v)| v.as_str()).unwrap_or("")
}

/// The text of /proc/settings.
pub fn list() -> String {
    let mut text = String::new();
    for (name, mut value) in current() {
        if name == "input.layout" {
            value = keyboard::layout_name().to_string(); // (Super+Space changes it, too)
        }
        text.push_str(&name);
        text.push('=');
        text.push_str(&value);
        text.push('\n');
    }
    text
}

/// An address, or zeros for an empty value.
fn address(value: &str) -> Result<Ip, &'static str> {
    if value.is_empty() {
        return Ok([0; 4]);
    }
    net::parse_ip(value).ok_or("that is not an IPv4 address (like 192.168.1.20)")
}

/// Up to three, with commas or spaces between them.
fn addresses(value: &str) -> Result<Vec<Ip>, &'static str> {
    let list = value.split([',', ' ']).filter(|p| !p.is_empty()).map(address).collect::<Result<Vec<Ip>, _>>()?;
    if list.len() > 3 {
        return Err("at most three name servers");
    }
    Ok(list)
}

fn check(name: &str, value: &str) -> Result<(), &'static str> {
    match name {
        "net.mode" if value == "dhcp" || value == "fixed" => Ok(()),
        "net.mode" => Err("net.mode is dhcp or fixed"),
        "net.address" | "net.mask" | "net.gateway" => address(value).map(|_| ()),
        "net.dns" => addresses(value).map(|_| ()),
        "net.renew" => Ok(()),
        "input.repeat_delay" => number(value, 200, 1000, "input.repeat_delay is 200 to 1000 (milliseconds)"),
        "input.repeat_rate" => number(value, 2, 30, "input.repeat_rate is 2 to 30 (a second)"),
        "input.pointer_speed" => number(value, 25, 400, "input.pointer_speed is 25 to 400 (percent)"),
        "clock.zone" => number(value, -720, 840, "clock.zone is -720 to 840 (minutes east of UTC)"),
        "input.layout" => {
            if keyboard::is_layout(value) {
                Ok(())
            } else {
                Err("there is no such keyboard layout (cat /proc/layouts lists them)")
            }
        }
        // (those that Super+Space goes through)
        "input.layouts" => {
            if value.split(',').all(keyboard::is_layout) && value.split(',').count() <= keyboard::RING_MAX {
                Ok(())
            } else {
                Err("input.layouts are up to 8 names from /proc/layouts with commas between them")
            }
        }
        "sound.volume" => number(value, 0, 100, "sound.volume is 0 to 100"),
        "sound.muted" => number(value, 0, 1, "sound.muted is 0 or 1"),
        "sound.microphone" => number(value, 0, 1, "sound.microphone is 0 or 1"),
        "sound.programs" | "sound.program" => match crate::sound::parse_programs(value) {
            Some(list) if name == "sound.programs" || list.len() == 1 => Ok(()),
            _ => Err("sound.programs are name:volume with commas between them (music:80,browser:50m)"),
        },
        "disk.eject" | "disk.check" | "disk.repair" => Ok(()),
        "display.mode" => {
            let mut parts = value.split('x');
            let w = parts.next().and_then(|p| p.parse::<u32>().ok());
            let h = parts.next().and_then(|p| p.parse::<u32>().ok());
            match (w, h) {
                _ if value == "auto" => Ok(()),
                (Some(w), Some(h)) if display::has_mode(w, h) => Ok(()),
                _ => Err("display.mode is auto or one of /proc/displaymodes"),
            }
        }
        "clock.set" => number(value, 1_577_836_800, 4_102_444_800, "clock.set is seconds since 1970 (2020 to 2100)"),
        _ => Err("there is no setting by that name (cat /proc/settings lists them)"),
    }
}

fn number(value: &str, low: i64, high: i64, problem: &'static str) -> Result<(), &'static str> {
    match value.parse::<i64>() {
        Ok(n) if n >= low && n <= high => Ok(()),
        _ => Err(problem),
    }
}

fn get_number(values: &[(String, String)], name: &str) -> i64 {
    get(values, name).parse().unwrap_or(0)
}

fn set(values: &mut [(String, String)], name: &str, value: &str) {
    if let Some(entry) = values.iter_mut().find(|(n, _)| n == name) {
        entry.1 = value.to_string();
    }
}

/// The volume of one program changes: "music:80". At 100 it need not be kept.
fn set_program(values: &mut Vec<(String, String)>, change: &str) {
    let name = change.rsplit_once(':').map_or("", |(name, _)| name);
    let old = get(values, "sound.programs").to_string();
    let mut list: Vec<&str> = old.split(',').filter(|p| !p.is_empty() && p.rsplit_once(':').map_or("", |(n, _)| n) != name).collect();
    if !change.ends_with(":100") {
        list.push(change);
    }
    let first = list.len().saturating_sub(64); // (the oldest are forgotten)
    let new = list[first..].join(",");
    match values.iter_mut().find(|(n, _)| n == "sound.programs") {
        Some(entry) => entry.1 = new,
        None => values.push(("sound.programs".to_string(), new)),
    }
}

/// The layout in use is always one of those Super+Space goes through. If
/// it is not, the list is what changes, or (`list_first`) the layout.
fn match_layouts(values: &mut Vec<(String, String)>, list_first: bool) {
    let layout = get(values, "input.layout").to_string();
    if !values.iter().any(|(n, _)| n == "input.layouts") {
        values.push(("input.layouts".to_string(), layout.clone()));
    }
    let list = get(values, "input.layouts").to_string();
    if list.split(',').any(|l| l == layout) {
        return;
    }
    if list_first {
        let first = list.split(',').next().unwrap_or("us").to_string();
        set(values, "input.layout", &first);
    } else if list.contains(',') && list.split(',').count() < keyboard::RING_MAX {
        set(values, "input.layouts", &alloc::format!("{},{}", list, layout));
    } else {
        set(values, "input.layouts", &layout);
    }
}

/// Make the keyboard, mouse and clock match the settings.
fn apply_others(values: &[(String, String)]) {
    keyboard::set_repeat(get_number(values, "input.repeat_delay") as u32, get_number(values, "input.repeat_rate") as u32);
    display::set_pointer_speed(get_number(values, "input.pointer_speed") as u32);
    clock::set_zone_minutes(get_number(values, "clock.zone") as i32);
    keyboard::set_layout(get(values, "input.layout"));
    keyboard::set_ring(get(values, "input.layouts"));
    crate::sound::set_volume(get_number(values, "sound.volume") as u32, get(values, "sound.muted") == "1");
    crate::sound::set_programs(crate::sound::parse_programs(get(values, "sound.programs")).unwrap_or_default(), get(values, "sound.microphone") != "0");
}

/// Make the network match the settings.
fn apply_net(values: &[(String, String)]) -> Result<(), &'static str> {
    if get(values, "net.mode") != "fixed" {
        return Ok(()); // (DHCP is what the stack does by itself)
    }
    let ip = address(get(values, "net.address"))?;
    if ip == [0; 4] {
        return Err("a fixed address needs net.address");
    }
    let mask = address(get(values, "net.mask"))?;
    net::set_fixed(ip, mask, address(get(values, "net.gateway"))?, addresses(get(values, "net.dns"))?);
    Ok(())
}

fn save(values: &[(String, String)]) {
    let mut text = String::from("# RDX's settings (see /proc/settings)\n");
    for (name, value) in values {
        text.push_str(name);
        text.push('=');
        text.push_str(value);
        text.push('\n');
    }
    if fs::write_here(FILE, text.as_bytes()).is_err() {
        serial::log("[settings] could not save /system.cfg\n");
    }
}

/// name=value lines (blank lines and # comments are skipped).
fn parse(text: &str) -> Result<Vec<(String, String)>, &'static str> {
    let mut changes = Vec::new();
    for line in text.lines() {
        let line = line.trim();
        if line.is_empty() || line.starts_with('#') {
            continue;
        }
        let (name, value) = line.split_once('=').ok_or("each line is name=value")?;
        let (name, value) = (name.trim(), value.trim());
        check(name, value)?;
        changes.push((name.to_string(), value.to_string()));
    }
    Ok(changes)
}

/// A write to /proc/settings.
pub fn write(data: &[u8]) -> Result<(), &'static str> {
    let text = core::str::from_utf8(data).map_err(|_| "settings are text")?;
    let changes = parse(text)?;
    // What belongs to the seat (keys, pointer, sound, screen) anybody at it
    // can change; the network, the clock and the disk only the system.
    const ANYBODY: &[&str] = &["input.", "sound.", "display.", "clock.zone"];
    if crate::sched::who().0 != 0 && changes.iter().any(|(name, _)| !ANYBODY.iter().any(|a| name.starts_with(a))) {
        return Err("you are not allowed to change that setting (sudo setting ...)");
    }
    let mut values = current();
    set(&mut values, "input.layout", keyboard::layout_name());
    let list_first = !changes.iter().any(|(name, _)| name == "input.layout");
    let mut net_changed = false;
    let mut others_changed = false;
    let mut renew = false;
    let mut set_time = None;
    let mut eject = false;
    for (name, value) in changes {
        if name.starts_with("net.") || name.starts_with("disk.") || name == "clock.set" {
            crate::guard::note("setting", &alloc::format!("{}={}", name, value));
        }
        if ACTIONS.contains(&name.as_str()) {
            renew |= name == "net.renew";
            eject |= name == "disk.eject";
            if name == "disk.check" || name == "disk.repair" {
                fs::ask_check(name == "disk.repair")?;
            }
            if name == "sound.program" {
                set_program(&mut values, &value);
                others_changed = true;
            }
            if name == "clock.set" {
                set_time = value.parse::<u64>().ok();
            }
            continue;
        }
        if name == "display.mode" && value != get(&values, "display.mode") {
            // For the boot code, which cannot read /system.cfg.
            let note = if value == "auto" { String::new() } else { alloc::format!("display={}\n", value) };
            crate::disk::set_boot_note(&note)?;
        }
        others_changed |= !name.starts_with("net.");
        net_changed |= name.starts_with("net.");
        match values.iter_mut().find(|(n, _)| *n == name) {
            Some(entry) => entry.1 = value,
            None => values.push((name, value)),
        }
    }
    if net_changed {
        // Check before anything changes; switching back to DHCP renews.
        if get(&values, "net.mode") == "fixed" {
            apply_net(&values)?;
        } else if get(&current(), "net.mode") == "fixed" {
            renew = true;
        }
    }
    if renew && get(&values, "net.mode") != "fixed" {
        net::renew();
    }
    if others_changed {
        match_layouts(&mut values, list_first);
        apply_others(&values);
    }
    if let Some(seconds) = set_time {
        clock::set(seconds);
    }
    *VALUES.lock() = values.clone();
    save(&values);
    if eject {
        // (After saving the settings, so they are on the disk too.)
        crate::xhci::eject()?;
    }
    Ok(())
}

/// At boot, after the filesystem and the network: take up the saved settings.
pub fn load() {
    let Some(data) = fs::read(FILE) else { return };
    let text = String::from_utf8_lossy(&data);
    let Ok(changes) = parse(&text) else {
        serial::log("[settings] /system.cfg has a mistake in it; using the defaults\n");
        return;
    };
    let mut values = current();
    for (name, value) in changes {
        if ACTIONS.contains(&name.as_str()) {
            continue;
        }
        match values.iter_mut().find(|(n, _)| *n == name) {
            Some(entry) => entry.1 = value,
            None => values.push((name, value)),
        }
    }
    if apply_net(&values).is_err() {
        serial::log("[settings] the saved network settings are incomplete; using DHCP\n");
    }
    match_layouts(&mut values, false);
    apply_others(&values);
    *VALUES.lock() = values;
}
