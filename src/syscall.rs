//! System calls: how ring 3 programs ask the kernel to do things.
//!
//! A program loads the call number into rax and up to three arguments into
//! rdi, rsi, rdx, then executes `int 0x80`. The result comes back in rax
//! (-1 on error). All other registers are preserved.
//!
//!   0 exit(code)                      1 write(buf, len)        to stdout
//!   2 getchar()                       3 sleep(ms)
//!   4 uptime_ms()                     5 getpid()
//!   6 sbrk(increment)                 7 file_read(name, buf, max)
//!   8 file_write(name, buf, len)      9 yield()
//!  10 console(op, a, b)              11 pollchar()
//!  12 thread_create(entry, a1, a2)   13 thread_exit()
//!  14 thread_join(tid)               15 gettid()
//!  16 cpu_count()                    17 fd_write(fd, buf, len)
//!  18 fd_read(fd, buf, max)          19 pipe(int fds[2])
//!  20 close(fd)                      21 spawn(cmdline, stdin_fd, stdout_fd)
//!  22 wait(pid)                      23 shm_open(name, size)
//!  24 shm_unlink(name)               25 file_list(index, name_buf, max)
//!  26 file_delete(name)              27 console_key()
//!  28 net_resolve(name, ip_out)      29 tcp_open(ip, port)
//!  30 tcp_wait(fd)                   31 tcp_listen(port)
//!  32 tcp_accept(fd)                 33 udp_open(port)
//!  34 udp_sendto(fd, ip, port, buf, len)
//!  35 udp_recvfrom(fd, buf, max, from_out)
//!  36 net_info(out)                  37 tcp_shutdown(fd)
//!  38 recv_nb(fd, buf, max)   non-blocking read (-2 = nothing yet)
//!  39 getcwd(buf)                   40 chdir(path)
//!  41 mkdir(path)                   42 rmdir(path, recursive)
//!
//! Calls with more than three arguments pass the fourth and fifth in r10
//! and r8.
//!
//! console ops: 0 clear, 1 goto(col,row), 2 size -> cols<<16|rows,
//! 3 color(rgb), 4 clear to end of line, 5 serial mirror on/off,
//! 6 move the cursor left by n cells without erasing.
//!
//!  43 signal(handler)                44 sigreturn()
//!  45 kill(pid, signal)              46 getenv(name, buf, max)
//!  47 setenv(name, value)            48 env_list(index, buf, max)
//!  49 time()   seconds since 1970    50 file_stat(path, out)
//!  51 proc_list(index, out)          52 sysinfo(out)
//!  53 power(op)   0 shut down, 1 restart
//!  54 isatty(fd)  1 if the descriptor is the console
//!  55 foreground(pids, count)   which processes Ctrl+C goes to
//!  56 open(path, mode)          0 read, 1 write, 2 append; returns a descriptor
//!  57 last_error(buf, max)      why this process's last failed call failed
//!  58 debug(op)                 kernel self-tests: 0 worker, 1 crash, 2 panic
//!  59 ping_send(ip, sequence)   60 ping_reply(sequence)
//!  61 poll(fds, count, timeout_ms)   wait until any of several is ready
//!  62 pty_open(int fds[2])          a pseudo-terminal: terminal end, program end
//!  63 pty_resize(fd, cols, rows)    64 spawn_fds(cmdline, in, out, err)
//!  65 display_open(info)            take over the screen, keys and mouse
//!  66 local_listen(name)            67 local_connect(name)
//!  68 local_accept(fd)              69 shm_close(address)
//!  70 pty_foreground(fd, pids, count)   who Ctrl+C and hang-up at that pty go to
//!  71 getrandom(buf, len)           unpredictable bytes (up to 4096), for keys
//!  72 sound(what, ...)              73 rename(from, to)
//!  74 proc_memory(pid)              75 memory of programs (see procmem.rs)
//!  76 file_seek(fd, offset, from)   77 file_truncate(fd, size)
//!  78 sync()                        79 time_us()   microseconds since boot
//!  80 sleep_until_us(time)              81 priority(pid, what, niceness)
//!  82 word_wait(addr, value, us)       83 word_wake(addr, count)
//!  87 jobs, for shells (Ctrl+Z, fg, bg)
//!  84 about files: links, owners, rights (see `about_file`)
//!
//! Calls that have to wait (for a key, a pipe, another process) do not block
//! inside the kernel. They back the instruction pointer up over the 2-byte
//! `int 0x80`, take the caller off the CPU until the thing it is waiting
//! for happens (see `sched::Wait`) and return, so the call simply runs again
//! when the caller is woken.
//!
//! Signals: a process that has called signal(handler) is not killed by
//! Ctrl+C or kill; instead its first thread is diverted into
//! handler(signal_number), and carries on where it was when that returns.
//! A call that was waiting is woken for this, and afterwards returns -4
//! ("interrupted") rather than going back to waiting.

use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;

use crate::arch::{self, Frame, TICK_HZ};
use crate::console;
use crate::exec::{self, HEAP_MAX};
use crate::memory::{self, PAGE};
use crate::pipe::{Fd, Pipe, Transfer};
use crate::sched::{self, Process, Wait};
use crate::pty::Pty;
use crate::{clock, disk, fs, input, net, procmem, shm, smp, sound};

const ERROR: u64 = u64::MAX;
/// What wait returns, if asked to, when the program has been stopped.
const STOPPED: i64 = -5;
const MAX_IO: u64 = 1024 * 1024;
/// How much of a file can be written in one call of file_write.
const MAX_FILE: u64 = 64 * 1024 * 1024;

/// Copy `len` bytes out of the calling process, refusing anything that is
/// not entirely its own readable memory.
fn user_bytes(addr: u64, len: u64) -> Option<Vec<u8>> {
    user_bytes_up_to(addr, len, MAX_IO)
}

fn user_bytes_up_to(addr: u64, len: u64, limit: u64) -> Option<Vec<u8>> {
    if len > limit || !memory::user_range_ok(memory::current_address_space(), addr, len, false) {
        return None;
    }
    let mut out = memory::try_room(len as usize)?;
    out.resize(len as usize, 0);
    memory::copy_from(memory::current_address_space(), addr, &mut out).then_some(out)
}

/// Copy bytes into the calling process, if the whole range is writable.
fn copy_to_user(addr: u64, data: &[u8]) -> bool {
    memory::copy_to(memory::current_address_space(), addr, data)
}

/// Read a NUL-terminated string of at most `max` bytes from the caller.
fn user_string(addr: u64, max: u64) -> Option<String> {
    let space = memory::current_address_space();
    let mut bytes = Vec::new();
    // Up to the end of each piece of 256: the string may end just before
    // memory that is not the program's.
    while (bytes.len() as u64) < max {
        let at = addr.checked_add(bytes.len() as u64)?;
        let mut piece = [0u8; 256];
        let n = ((256 - at % 256).min(max - bytes.len() as u64)) as usize;
        if !memory::copy_from(space, at, &mut piece[..n]) {
            return None;
        }
        if let Some(end) = piece[..n].iter().position(|&b| b == 0) {
            bytes.extend_from_slice(&piece[..end]);
            if bytes.is_empty() {
                return None;
            }
            // (Not UTF-8: taken as Latin-1, so that nothing is lost.)
            return Some(String::from_utf8(bytes).unwrap_or_else(|e| e.as_bytes().iter().map(|&b| b as char).collect()));
        }
        bytes.extend_from_slice(&piece[..n]);
    }
    None
}

fn user_name(addr: u64) -> Option<String> {
    user_string(addr, 64)
}

fn sbrk(increment: i64) -> u64 {
    const SMALL: u64 = 6 * 1024 * 1024; // (memory::room_for)
    let Some(process) = sched::current_process() else { return ERROR };
    // Held throughout, so two threads growing the heap at once take turns.
    let mut brk = process.brk.lock();
    let old = *brk;
    let Some(new) = old.checked_add_signed(increment) else { return ERROR };
    let start = process.layout.heap;
    if new < start || new > start + HEAP_MAX {
        return ERROR;
    }
    if increment > 0 && !memory::room_for(increment as u64, new - start <= SMALL) {
        return fail("there is not enough memory free");
    }
    // Promise the pages the heap grew into. (Shrinking keeps what is there.)
    let page = (old + PAGE - 1) & !(PAGE - 1);
    if page < new && !memory::promise_user(process.space, page, (new + PAGE - 1) & !(PAGE - 1), true) {
        return ERROR;
    }
    *brk = new;
    old
}

/// How a call that may have to wait turned out.
enum Outcome {
    Value(u64),
    /// Not possible yet: wait for this, then run the call again.
    Retry(Wait),
    /// The other end of the pipe is gone and will never read this: the
    /// writer is ended, as `yes | head` needs.
    BrokenPipe,
}

/// Close everything a finished process had open, now rather than whenever
/// its memory is reclaimed: something may be waiting for the pipe to end.
fn close_all(process: Option<Arc<Process>>) {
    if let Some(process) = process {
        let fds = core::mem::take(&mut *process.fds.lock());
        drop(fds);
    }
}

fn fd_write(fd: u64, data: &[u8]) -> Outcome {
    let Some(process) = sched::current_process() else { return Outcome::Value(ERROR) };
    let mut fds = process.fds.lock();
    match fds.get_mut(fd as usize).and_then(|slot| slot.as_mut()) {
        None => Outcome::Value(ERROR),
        Some(Fd::Console) => {
            crate::console::print_bytes(data);
            Outcome::Value(data.len() as u64)
        }
        Some(target) => match target.write(data) {
            Transfer::Done(n) => Outcome::Value(n as u64),
            Transfer::WouldBlock => Outcome::Retry(target.write_channel()),
            Transfer::Closed if matches!(target, Fd::PipeWrite(_)) => Outcome::BrokenPipe,
            Transfer::Closed => Outcome::Value(ERROR),
            Transfer::Failed(why) => {
                *process.last_error.lock() = why;
                Outcome::Value(ERROR)
            }
        },
    }
}

/// Read up to `max` bytes. Returns the bytes; empty means end of input.
/// From a pseudo-terminal, `raw` takes keystrokes exactly as they come;
/// otherwise it reads like the console does (a line at a time, echoed).
fn fd_read(fd: u64, max: usize, raw: bool) -> Result<Vec<u8>, Outcome> {
    if is_terminal(fd) && typing_is_for_others() {
        return Err(Outcome::Retry(Wait::Input));
    }
    let Some(process) = sched::current_process() else { return Err(Outcome::Value(ERROR)) };
    let mut fds = process.fds.lock();
    match fds.get_mut(fd as usize).and_then(|slot| slot.as_mut()) {
        None => Err(Outcome::Value(ERROR)),
        Some(Fd::PtySlave(pty)) if !raw => {
            let pty = pty.clone();
            pty.slave_read_line(max).map_err(|_| Outcome::Retry(pty.channel()))
        }
        Some(Fd::Console) => {
            // Keyboard: wait for at least one key, echo what is typed, and
            // hand over what is there, up to the end of a line. Ctrl+D on
            // its own means "end of input".
            let mut data = Vec::new();
            while data.len() < max {
                match input::pop() {
                    None => break,
                    Some(0x04) => {
                        if !data.is_empty() {
                            input::unpop(0x04); // deliver the text first, then the end
                        }
                        return Ok(data);
                    }
                    Some(b) => {
                        crate::console::print_bytes(&[b]);
                        data.push(b);
                        if b == b'\n' {
                            break;
                        }
                    }
                }
            }
            if data.is_empty() { Err(Outcome::Retry(Wait::Input)) } else { Ok(data) }
        }
        Some(source) => {
            let mut data = vec![0u8; max];
            match source.read(&mut data) {
                Transfer::Done(n) => {
                    data.truncate(n);
                    Ok(data)
                }
                Transfer::WouldBlock => Err(Outcome::Retry(source.read_channel())),
                Transfer::Closed => Ok(Vec::new()),
                Transfer::Failed(why) => {
                    *process.last_error.lock() = why;
                    Err(Outcome::Value(ERROR))
                }
            }
        }
    }
}

/// What the calling process treats as its terminal: the first of its
/// standard output, standard error and standard input that is one. Screen
/// control and Ctrl+C are about this terminal.
enum Term {
    Console,
    Pty(Arc<Pty>),
}

fn terminal() -> Term {
    let Some(process) = sched::current_process() else { return Term::Console };
    let fds = process.fds.lock();
    for i in [1, 2, 0] {
        match fds.get(i).and_then(|slot| slot.as_ref()) {
            Some(Fd::Console) => return Term::Console,
            Some(Fd::PtySlave(pty)) => return Term::Pty(pty.clone()),
            _ => {}
        }
    }
    Term::Console
}

/// The caller wants what is typed at a terminal, but that is another job's
/// now (see `Foreground::not_yet`): it has been stopped until then.
fn typing_is_for_others() -> bool {
    match terminal() {
        Term::Console => sched::foreground().not_yet(),
        Term::Pty(pty) => pty.foreground().not_yet(),
    }
}

/// Is this descriptor of the caller's a terminal?
fn is_terminal(fd: u64) -> bool {
    sched::current_process().is_some_and(|process| process.fds.lock().get(fd as usize).and_then(|slot| slot.as_ref()).is_some_and(|fd| fd.is_terminal()))
}

/// Screen control for a program whose terminal is a pty: the standard
/// ANSI escape sequence for it, which the terminal carries out.
fn pty_control(pty: &Pty, op: u64, b: u64, c: u64) -> u64 {
    let sequence = match op {
        0 => alloc::format!("\x1b[2J\x1b[H"),
        1 => alloc::format!("\x1b[{};{}H", c + 1, b + 1),
        2 => {
            let (cols, rows) = pty.size();
            return ((cols as u64) << 16) | rows as u64;
        }
        3 => alloc::format!("\x1b[38;2;{};{};{}m", (b >> 16) & 0xFF, (b >> 8) & 0xFF, b & 0xFF),
        4 => alloc::format!("\x1b[K"),
        5 => return 0, // copying to the serial log is the console's business
        6 if b > 0 => alloc::format!("\x1b[{}D", b.min(4096)),
        6 => return 0,
        _ => return ERROR,
    };
    pty.control(sequence.as_bytes());
    0
}

fn stdin_is_console() -> bool {
    sched::current_process().map_or(true, |p| p.fds.lock().first().and_then(|f| f.as_ref()).map_or(false, Fd::is_console))
}

/// The calling process's working directory, as a filesystem key.
fn cwd() -> String {
    sched::current_process().map_or_else(String::new, |p| p.cwd.lock().clone())
}

/// Resolve a user-supplied path against the process's working directory.
fn resolve_user(addr: u64) -> Option<String> {
    let key = user_string(addr, 256).map(|path| fs::resolve(&cwd(), &path))?;
    if let Some(process) = sched::current_process().filter(|_| sched::who().0 != 0) {
        let copy = key.clone();
        let old = core::mem::replace(&mut *process.last_path.lock(), copy);
        drop(old);
    }
    Some(key)
}

/// Record why a system call is failing (for `last_error`) and return -1.
fn fail(reason: &'static str) -> u64 {
    if let Some(process) = sched::current_process() {
        *process.last_error.lock() = reason;
        crate::guard::refused(reason);
    }
    ERROR
}

/// Start a program for the calling process. Its standard input and output
/// are copies of the caller's descriptors `stdin_fd` / `stdout_fd` (or of
/// the caller's own standard ones, for -1); its descriptor 2 is a copy of
/// the caller's. Returns the process ID, -1 if there is no such program, or
/// -2 if it could not be started (`last_error` says why).
fn spawn(cmdline: &str, stdin_fd: i64, stdout_fd: i64, stderr_fd: i64) -> u64 {
    const NOT_RUNNABLE: u64 = (-2i64) as u64;
    let Some(process) = sched::current_process() else { return ERROR };
    let Some(program) = cmdline.split(|c: char| c.is_whitespace() || c == exec::SEPARATOR).find(|w| !w.is_empty()) else { return fail("there is no command") };
    let working = process.cwd.lock().clone();
    let env = process.env.lock().clone();
    let path = String::from(exec::env_get(&env, "PATH").unwrap_or(exec::DEFAULT_PATH));
    let Some((file, image)) = exec::resolve(program, &working, &path) else {
        return fail("no such program");
    };
    let table = {
        let fds = process.fds.lock();
        let pick = |wanted: i64, default: usize| {
            let index = if wanted < 0 { default } else { wanted as usize };
            fds.get(index).and_then(|slot| slot.clone())
        };
        let (Some(stdin), Some(stdout)) = (pick(stdin_fd, 0), pick(stdout_fd, 1)) else {
            fail("no such descriptor");
            return NOT_RUNNABLE;
        };
        let stderr = pick(stderr_fd, 2).unwrap_or(Fd::Console);
        vec![Some(stdin), Some(stdout), Some(stderr)]
    };
    match exec::spawn(&file, &image, cmdline, table, working, env) {
        Ok(pid) => pid as u64,
        Err(reason) => {
            fail(reason);
            NOT_RUNNABLE
        }
    }
}

/// The machine is about to be switched off: nothing is started any more.
pub static LEAVING: core::sync::atomic::AtomicBool = core::sync::atomic::AtomicBool::new(false);

/// Switch off (or restart), after the files are safe.
pub fn power(restart: bool) -> ! {
    use core::sync::atomic::Ordering;
    LEAVING.store(true, Ordering::SeqCst);
    // The other programs are asked to end, and get two seconds for it.
    let others = || -> Vec<u32> {
        let me = sched::current_pid();
        let mut pids: Vec<u32> = sched::list().iter().filter(|t| t.user && t.pid != me && t.state != sched::State::Dead).map(|t| t.pid).collect();
        pids.dedup();
        pids
    };
    sched::signal_pids(&others(), sched::SIGTERM);
    let until = arch::ticks() + 2 * TICK_HZ;
    while arch::ticks() < until && !others().is_empty() {
        sched::sleep_ms(20);
    }
    sched::reap(); // (closes their files)
    match fs::stop() {
        Ok(true) => crate::println!("The files are saved."),
        Ok(false) => {}
        Err(why) => crate::println!("WARNING: the last changes to files are not saved: {}", why),
    }
    if restart { arch::reboot() } else { arch::shutdown() }
}

/// For testing (kernel_debug(3)): what is below a kernel stack must stop this.
#[inline(never)]
pub fn use_all_stack(depth: u64) -> u64 {
    let room = core::hint::black_box([depth; 64]);
    if depth > 1 << 30 { 0 } else { use_all_stack(depth + 1) + core::hint::black_box(room)[(depth % 64) as usize] }
}

/// Put something into the calling process's descriptor table; returns its
/// descriptor number.
fn install(fd: Fd) -> u64 {
    let Some(process) = sched::current_process() else { return ERROR };
    let mut fds = process.fds.lock();
    let slot = match fds.iter().position(|s| s.is_none()) {
        Some(slot) => slot,
        None if fds.len() < 64 => {
            fds.push(None);
            fds.len() - 1
        }
        None => return ERROR, // too many open descriptors; `fd` is dropped
    };
    fds[slot] = Some(fd);
    slot as u64
}

enum FileOf {
    Open(Arc<fs::Open>),
    /// One in memory: its length, and the place in it.
    Data(u64, u64),
}

/// The file behind a descriptor of the calling process.
fn file_of(fd: u64) -> Option<FileOf> {
    let process = sched::current_process()?;
    let fds = process.fds.lock();
    match fds.get(fd as usize)?.as_ref()? {
        Fd::File(file) => Some(FileOf::Open(file.clone())),
        Fd::Data { data, position } => Some(FileOf::Data(data.len() as u64, *position as u64)),
        _ => None,
    }
}

/// The network socket behind a descriptor of the calling process.
fn socket_of(fd: u64) -> Option<u32> {
    let process = sched::current_process()?;
    let fds = process.fds.lock();
    fds.get(fd as usize)?.as_ref()?.socket()
}

/// Copy a string to the caller as NUL-terminated text, cut to fit `max`
/// bytes. Returns the string's full length, or ERROR.
fn string_to_user(text: &str, addr: u64, max: u64) -> u64 {
    if max == 0 {
        return ERROR;
    }
    let mut bytes = text.as_bytes().to_vec();
    bytes.truncate(max as usize - 1);
    bytes.push(0);
    if copy_to_user(addr, &bytes) { text.len() as u64 } else { ERROR }
}

/// One line of the task list, as proc_list hands it to programs (64 bytes):
/// pid, tid, state, cpu (-1: none) as 32-bit values; CPU time used and
/// uptime at start, both in milliseconds, as 64-bit; then a 16-bit "is a
/// user program" flag, what it waits for (16 bits, WAIT_NAMES in rdx.h) and the name in the remaining 28 bytes.
fn task_record(t: &sched::TaskInfo) -> [u8; 64] {
    let mut record = [0u8; 64];
    let state: u32 = match t.state {
        sched::State::Ready | sched::State::Sleeping | sched::State::Blocked if t.stopped => 5,
        sched::State::Ready => 0,
        sched::State::Running => 1,
        sched::State::Sleeping => 2,
        sched::State::Blocked => 3,
        sched::State::Dead => 4,
    };
    record[0..4].copy_from_slice(&t.pid.to_le_bytes());
    record[4..8].copy_from_slice(&t.id.to_le_bytes());
    record[8..12].copy_from_slice(&state.to_le_bytes());
    record[12..16].copy_from_slice(&t.cpu.map_or(-1i32, |c| c as i32).to_le_bytes());
    record[16..24].copy_from_slice(&(t.cpu_us / 1000).to_le_bytes());
    record[24..32].copy_from_slice(&(t.started * 1000 / TICK_HZ).to_le_bytes());
    record[32..34].copy_from_slice(&(t.user as u16).to_le_bytes());
    let waits: u16 = match t.waiting {
        None => 0,
        Some(sched::Wait::Input) => 1,
        Some(sched::Wait::Pipe(_)) => 2,
        Some(sched::Wait::Exit) => 3,
        Some(sched::Wait::Net) => 4,
        Some(sched::Wait::NetWork) | Some(sched::Wait::DiskWork) => 5,
        Some(sched::Wait::Disk) => 6,
        Some(sched::Wait::Poll) => 7,
        Some(sched::Wait::Word(_)) => 8,
    };
    record[34..36].copy_from_slice(&waits.to_le_bytes());
    let name = t.name.as_bytes();
    let n = name.len().min(27);
    record[36..36 + n].copy_from_slice(&name[..n]);
    record
}

/// Facts about the machine and the system, as sysinfo hands them to
/// programs: ten 64-bit numbers, the version as text (16 bytes), then the
/// time zone in minutes east of UTC (a signed 64-bit number).
fn system_record() -> [u8; 104] {
    let m = memory::stats();
    let d = disk::info();
    let (file_bytes, file_count) = fs::usage();
    let numbers: [u64; 10] = [
        m.total_bytes,
        m.used_bytes,
        m.heap_size as u64,
        m.heap_used as u64,
        d.as_ref().map_or(0, |d| d.capacity_bytes),
        d.as_ref().map_or(0, |d| d.used_bytes),
        smp::online() as u64,
        arch::ticks() * 1000 / TICK_HZ,
        file_bytes as u64,
        file_count as u64,
    ];
    let mut record = [0u8; 104];
    for (i, n) in numbers.iter().enumerate() {
        record[i * 8..i * 8 + 8].copy_from_slice(&n.to_le_bytes());
    }
    let version = env!("CARGO_PKG_VERSION").as_bytes();
    let n = version.len().min(15);
    record[80..80 + n].copy_from_slice(&version[..n]);
    record[96..104].copy_from_slice(&(crate::clock::zone_minutes() as i64).to_le_bytes());
    record
}

/// Read a 4-byte IPv4 address from the caller.
fn user_ip(addr: u64) -> Option<net::Ip> {
    user_bytes(addr, 4).map(|b| [b[0], b[1], b[2], b[3]])
}

/// what=0 info(path, out), 1 the same of a link itself; 2 chmod(path, mode);
/// 3 chown(path, owner, group), -1: as it is; 4 link(target, path);
/// 5 readlink(path, buf, max).
fn about_file(what: u64, a: u64, b: u64, c: u64) -> u64 {
    let same = |id: u64| if id as i64 == -1 { None } else { Some(id as u32) };
    let done = |r: Result<(), &'static str>| r.map_or_else(fail, |_| 0);
    if what == 4 {
        return match (user_string(a, 1024), resolve_user(b)) {
            (Some(target), Some(key)) => done(fs::make_link(&target, &key)),
            _ => fail("bad file name"),
        };
    }
    let Some(key) = resolve_user(a) else { return fail("bad file name") };
    match what {
        0 | 1 => match fs::info(&key, what == 0) {
            Ok(i) => {
                let mut bytes = Vec::with_capacity(40);
                for n in [i.size, i.changed, i.made] {
                    bytes.extend_from_slice(&n.to_le_bytes());
                }
                for n in [i.owner, i.group, i.mode as u32, i.kind as u32] {
                    bytes.extend_from_slice(&n.to_le_bytes());
                }
                if copy_to_user(b, &bytes) { 0 } else { ERROR }
            }
            Err(reason) => fail(reason),
        },
        2 => done(fs::set_rights(&key, Some(b as u16), None, None)),
        3 => done(fs::set_rights(&key, None, same(b), same(c))),
        5 => match fs::read_link(&key) {
            Ok(target) => string_to_user(&target, b, c),
            Err(reason) => fail(reason),
        },
        _ => ERROR,
    }
}

pub fn handle(frame: *mut Frame) -> *mut Frame {
    let f = unsafe { &mut *frame };
    if f.cs & 3 != 3 {
        return frame; // system calls are for ring 3 only
    }
    let (number, a, b, c) = (f.rax, f.rdi, f.rsi, f.rdx);
    let (d, e) = (f.r10, f.r8);
    // Read before any "is it there yet?" check below, so that a wake-up
    // arriving between the check and going to sleep is never missed.
    let seen = sched::events();
    let resumed = sched::syscall_started();
    fs::take_waiting();

    // Wait for something, then run this same system call again.
    macro_rules! retry {
        ($on:expr) => {{
            f.rip -= 2;
            sched::block_current($on, seen);
            return sched::schedule(frame, sched::Why::Turn);
        }};
    }
    macro_rules! settle {
        ($outcome:expr) => {
            match $outcome {
                Outcome::Value(v) => v,
                Outcome::Retry(on) => retry!(on),
                Outcome::BrokenPipe => {
                    close_all(sched::exit_current(141));
                    return sched::schedule(frame, sched::Why::Turn);
                }
            }
        };
    }

    f.rax = match number {
        // exit. Files and pipes are closed first, so that whoever is waiting
        // for this process finds its output complete the moment it is gone.
        0 => {
            close_all(sched::current_process());
            close_all(sched::exit_current(a as i64));
            return sched::schedule(frame, sched::Why::Turn);
        }
        // write: to standard output
        1 => match user_bytes(a, b) {
            Some(bytes) => settle!(fd_write(1, &bytes)),
            None => ERROR,
        },
        // getchar: one byte of standard input, or -1 at its end. From the
        // keyboard this is raw: no echo, and every key comes straight through.
        2 => {
            if stdin_is_console() {
                if typing_is_for_others() {
                    retry!(Wait::Input);
                }
                match input::pop() {
                    Some(ch) => ch as u64,
                    None => retry!(Wait::Input),
                }
            } else {
                match fd_read(0, 1, true) {
                    Ok(data) => data.first().map_or(ERROR, |&b| b as u64),
                    Err(outcome) => settle!(outcome),
                }
            }
        }
        // sleep
        3 => {
            f.rax = 0;
            sched::sleep_current(crate::timer::now_us().saturating_add(a.saturating_mul(1000)));
            return sched::schedule(frame, sched::Why::Turn);
        }
        // uptime_ms
        4 => crate::timer::now_us() / 1000,
        // getpid
        5 => sched::current_pid() as u64,
        // sbrk
        6 => sbrk(a as i64),
        // file_read: returns the file's full size, copies at most `max` bytes
        7 => match resolve_user(a).ok_or("bad file name").and_then(|key| fs::read_start(&key, c)) {
            Ok((size, data)) => {
                let n = size.min(c) as usize;
                if copy_to_user(b, &data[..n]) { size } else { ERROR }
            }
            Err(reason) => fail(reason),
        },
        // file_write
        8 if c > MAX_FILE => fail("that is too much to be written at once (use open and write)"),
        8 if !memory::heap_has_room(c as usize) => fail("there is not enough memory for that file"),
        8 => match (resolve_user(a), user_bytes_up_to(b, c, MAX_FILE)) {
            (Some(key), Some(data)) => match fs::write(&key, &data) {
                Ok(()) => 0,
                Err(reason) => fail(reason),
            },
            _ => fail("bad file name or data"),
        },
        // yield
        9 => {
            f.rax = 0;
            return sched::schedule(frame, sched::Why::Yield);
        }
        // console control
        10 => match terminal() {
            Term::Pty(pty) => pty_control(&pty, a, b, c),
            Term::Console => match a {
            0 => {
                console::clear();
                0
            }
            1 => {
                console::goto(b as usize, c as usize);
                0
            }
            2 => {
                let (cols, rows) = console::size();
                ((cols as u64) << 16) | rows as u64
            }
            3 => {
                console::set_fg(b as u32 & 0xFF_FFFF);
                0
            }
            4 => {
                console::clear_to_eol();
                0
            }
            5 => {
                console::set_mirror(b != 0);
                0
            }
            6 => {
                console::left((b as usize).min(4096));
                0
            }
            _ => ERROR,
            },
        },
        // pollchar: like getchar, but returns -1 instead of waiting
        11 => {
            if stdin_is_console() {
                if typing_is_for_others() {
                    retry!(Wait::Input);
                }
                input::pop().map_or(ERROR, |ch| ch as u64)
            } else {
                match fd_read(0, 1, true) {
                    Ok(data) => data.first().map_or(ERROR, |&b| b as u64),
                    Err(Outcome::Retry(on)) if sched::is_stopped(sched::current_pid()) => retry!(on),
                    Err(_) => ERROR,
                }
            }
        }
        // thread_create(entry, arg1, arg2): returns the new thread's ID
        12 => {
            if memory::user_range_ok(memory::current_address_space(), a, 1, false) {
                sched::spawn_thread(a, b, c).map_or(ERROR, |tid| tid as u64)
            } else {
                ERROR
            }
        }
        // thread_exit: end the calling thread only
        13 => {
            close_all(sched::exit_thread());
            return sched::schedule(frame, sched::Why::Turn);
        }
        // thread_join(tid): wait until that thread has finished
        14 => {
            if sched::thread_alive(a as u32) && a as u32 != sched::current_id() {
                retry!(Wait::Exit);
            }
            0
        }
        // gettid
        15 => sched::current_id() as u64,
        // cpu_count: how many cores the kernel is using
        16 => smp::online() as u64,
        // fd_write: may write less than asked when a pipe fills up
        17 => match user_bytes(b, c) {
            Some(bytes) => settle!(fd_write(a, &bytes)),
            None => ERROR,
        },
        // fd_read: 0 means end of input
        18 => match fd_read(a, c.min(64 * 1024) as usize, false) {
            Ok(data) => {
                if copy_to_user(b, &data) { data.len() as u64 } else { ERROR }
            }
            Err(outcome) => settle!(outcome),
        },
        // pipe: stores the read end's and write end's descriptor numbers
        19 => match sched::current_process() {
            Some(process) => {
                let (read_end, write_end) = Pipe::create();
                let mut fds = process.fds.lock();
                let mut numbers = [0i32; 2];
                for (i, end) in [read_end, write_end].into_iter().enumerate() {
                    let slot = fds.iter().position(|s| s.is_none()).unwrap_or_else(|| {
                        fds.push(None);
                        fds.len() - 1
                    });
                    fds[slot] = Some(end);
                    numbers[i] = slot as i32;
                }
                let bytes = [numbers[0].to_le_bytes(), numbers[1].to_le_bytes()].concat();
                if copy_to_user(a, &bytes) && fds.len() <= 64 {
                    0
                } else {
                    let closed = [fds[numbers[0] as usize].take(), fds[numbers[1] as usize].take()];
                    drop(fds);
                    drop(closed);
                    ERROR
                }
            }
            None => ERROR,
        },
        // close
        20 => match sched::current_process() {
            Some(process) => {
                let closed = process.fds.lock().get_mut(a as usize).and_then(|slot| slot.take());
                if closed.is_some() { 0 } else { ERROR }
            }
            None => ERROR,
        },
        // spawn: start another program; returns its process ID
        21 => match user_string(a, exec::COMMAND_MAX) {
            Some(cmdline) => spawn(&cmdline, b as i64, c as i64, -1),
            None => ERROR,
        },
        // wait: until a process has finished; returns its exit code, or -1
        // if it was killed. "Finished" means completely gone: its files
        // written out and its memory reclaimed, which is done right here
        // rather than left for an idle moment.
        22 => {
            if a as u32 != sched::current_pid() {
                sched::reap();
                if sched::exists(a as u32) {
                    if b == 1 && sched::is_stopped(a as u32) {
                        f.rax = STOPPED as u64;
                        return frame;
                    }
                    retry!(Wait::Exit);
                }
            }
            sched::exit_code(a as u32).map_or(ERROR, |code| code as u64)
        }
        // shm_open: map the named shared memory object (creating it with
        // `size` bytes if new); returns its address in this process
        23 => match (user_name(a), sched::current_process()) {
            (Some(name), Some(process)) => match shm::open(&name, b) {
                Some(object) => {
                    use core::sync::atomic::Ordering;
                    let address = process.shm_next.fetch_add(object.size() + PAGE, Ordering::Relaxed);
                    if shm::map(&object, process.space, process.layout.shared, address) {
                        process.shared.lock().push((address, object));
                        address
                    } else {
                        ERROR
                    }
                }
                None => ERROR,
            },
            _ => ERROR,
        },
        // shm_unlink
        24 => match user_name(a) {
            Some(name) if shm::unlink(&name) => 0,
            _ => ERROR,
        },
        // file_list: the index-th entry of the working directory. Writes the
        // entry's name; returns its size, or -2 for a directory, or -1 past
        // the end.
        25 => match fs::list(&cwd()).get(a as usize) {
            Some(entry) => {
                let mut bytes = entry.name.as_bytes().to_vec();
                bytes.truncate((c as usize).saturating_sub(1));
                bytes.push(0);
                if c == 0 || !copy_to_user(b, &bytes) {
                    ERROR
                } else if entry.is_dir {
                    (-2i64) as u64
                } else {
                    entry.size as u64
                }
            }
            None => ERROR,
        },
        // file_delete (files only; directories use rmdir)
        26 => match resolve_user(a) {
            Some(key) => fs::remove(&key).map_or_else(fail, |_| 0),
            None => ERROR,
        },
        // console_key: wait for a key from the keyboard itself, even when
        // standard input is a pipe or a file (what a pager needs)
        27 if typing_is_for_others() => retry!(Wait::Input),
        27 => match terminal() {
            Term::Console => match input::pop() {
                Some(ch) => ch as u64,
                None => retry!(Wait::Input),
            },
            Term::Pty(pty) => {
                let mut key = [0u8; 1];
                match pty.slave_read_raw(&mut key) {
                    Transfer::Done(_) => key[0] as u64,
                    Transfer::WouldBlock => retry!(pty.channel()),
                    Transfer::Closed | Transfer::Failed(_) => ERROR,
                }
            }
        },
        // net_resolve: host name (or dotted address) -> 4-byte address
        28 => match user_string(a, 256) {
            Some(name) => match net::lookup(&name) {
                net::Lookup::Found(ip) => {
                    if copy_to_user(b, &ip) { 0 } else { ERROR }
                }
                net::Lookup::Pending => retry!(Wait::Net),
                net::Lookup::Failed => ERROR,
            },
            None => ERROR,
        },
        // tcp_open: begin connecting; returns a descriptor at once
        29 => match user_ip(a).and_then(|ip| net::tcp_open(ip, b as u16)) {
            Some(socket) => install(Fd::Socket(Arc::new(socket))),
            None => ERROR,
        },
        // tcp_wait: until that connection is established (0) or has failed (-1)
        30 => match socket_of(a).map(net::tcp_connected) {
            Some(net::Connect::Connected) => 0,
            Some(net::Connect::Connecting) => retry!(Wait::Net),
            _ => ERROR,
        },
        // tcp_listen: accept connections on a port
        31 => match net::tcp_listen(a as u16) {
            Some(socket) => install(Fd::Socket(Arc::new(socket))),
            None => ERROR,
        },
        // tcp_accept: wait for an incoming connection; returns its descriptor
        32 => match socket_of(a).map(net::tcp_accept) {
            Some(Ok(Some(socket))) => install(Fd::Socket(Arc::new(socket))),
            Some(Ok(None)) => retry!(Wait::Net),
            _ => ERROR,
        },
        // udp_open: a UDP port (0 = any free one)
        33 => match net::udp_open(a as u16) {
            Some(socket) => install(Fd::Socket(Arc::new(socket))),
            None => ERROR,
        },
        // udp_sendto(fd, ip, port, buf, len)
        34 => match (socket_of(a), user_ip(b), user_bytes(d, e.min(2048))) {
            (Some(socket), Some(ip), Some(data)) => match net::udp_send(socket, ip, c as u16, &data) {
                net::Io::Done(n) => n as u64,
                net::Io::WouldBlock => retry!(Wait::Net),
                net::Io::Closed => ERROR,
            },
            _ => ERROR,
        },
        // udp_recvfrom(fd, buf, max, from_out): from_out gets 4 address
        // bytes then the port (2 bytes, little-endian); it may be null
        35 => match socket_of(a).map(net::udp_receive) {
            Some(Ok(Some((ip, port, data)))) => {
                let n = data.len().min(c as usize);
                let mut from = ip.to_vec();
                from.extend_from_slice(&port.to_le_bytes());
                if copy_to_user(b, &data[..n]) && (d == 0 || copy_to_user(d, &from)) { n as u64 } else { ERROR }
            }
            Some(Ok(None)) => retry!(Wait::Net),
            _ => ERROR,
        },
        // net_info: 16 bytes - address, mask, gateway, DNS server
        36 => match net::config() {
            Some(config) => {
                if copy_to_user(a, &config.concat()) { 0 } else { ERROR }
            }
            None => ERROR,
        },
        // tcp_shutdown: finish sending, keep receiving
        37 => match socket_of(a) {
            Some(socket) if net::tcp_shutdown(socket) => 0,
            _ => ERROR,
        },
        // recv_nb(fd, buf, max): like read, but when there is nothing to
        // read yet it returns -2 at once instead of waiting. This lets a
        // program enforce its own timeout on a slow or silent peer.
        38 => match fd_read(a, c.min(64 * 1024) as usize, false) {
            Ok(data) => {
                if copy_to_user(b, &data) { data.len() as u64 } else { ERROR }
            }
            Err(Outcome::Retry(_)) => (-2i64) as u64,
            Err(other) => settle!(other),
        },
        // getcwd: the working directory as a path like "/docs"
        39 => {
            let path = fs::display_path(&cwd());
            if copy_to_user(a, &[path.as_bytes(), &[0]].concat()) { 0 } else { ERROR }
        }
        // chdir: change the working directory (must be an existing directory)
        40 => match (resolve_user(a), sched::current_process()) {
            (Some(key), Some(process)) => match fs::may_enter(&key) {
                Ok(()) => {
                    *process.cwd.lock() = key;
                    0
                }
                Err(reason) => fail(reason),
            },
            _ => fail("no such directory"),
        },
        // mkdir
        41 => match resolve_user(a).map(|key| fs::make_dir(&key)) {
            Some(Ok(())) => 0,
            Some(Err(reason)) => fail(reason),
            None => fail("bad directory name"),
        },
        // rmdir(path, recursive)
        42 => match resolve_user(a).map(|key| fs::remove_dir(&key, b != 0)) {
            Some(Ok(())) => 0,
            Some(Err(reason)) => fail(reason),
            None => fail("bad directory name"),
        },
        // signal(handler): call handler(signal_number) instead of ending
        // the process when a signal arrives; 0 goes back to that default
        43 => {
            if a == 0 || memory::user_range_ok(memory::current_address_space(), a, 1, false) {
                sched::set_signal_handler(a, b as u32);
                0
            } else {
                ERROR
            }
        }
        // sigreturn: a signal handler has finished (reached through the
        // return address the kernel gave it). Restores every register, so
        // nothing is "returned".
        44 => {
            if sched::signal_return(frame) {
                return frame;
            }
            ERROR
        }
        // kill(pid, signal): 2 interrupt, 15 terminate (both can be handled
        // by the target), 9 kill (cannot); 19 stop, 18 go on. A pid below 0
        // is a whole job (see 87).
        45 => {
            let sent = if (a as i64) < 0 { sched::signal_job((a as i64).unsigned_abs() as u32, b as u32) } else { sched::send_signal(a as u32, b as u32) };
            let result = sent.map_or_else(fail, |_| 0);
            // The caller may just have ended itself.
            f.rax = result;
            return sched::schedule(frame, sched::Why::Turn);
        }
        // getenv: the variable's value; returns its length, -1 if unset
        46 => match (user_name(a), sched::current_process()) {
            (Some(name), Some(process)) => {
                let value = exec::env_get(&process.env.lock(), &name).map(String::from);
                value.map_or(ERROR, |value| string_to_user(&value, b, c))
            }
            _ => ERROR,
        },
        // setenv(name, value): for this process and the programs it starts
        // from now on. A null value removes the variable.
        47 => match (user_name(a), sched::current_process()) {
            (Some(name), Some(process)) if !name.contains('=') => {
                let value = if b == 0 { None } else { Some(user_string(b, 65536).unwrap_or_default()) };
                let mut env = process.env.lock();
                env.retain(|(n, _)| *n != name);
                match value {
                    Some(value) if env.len() < 128 => {
                        env.push((name, value));
                        0
                    }
                    Some(_) => ERROR,
                    None => 0,
                }
            }
            _ => ERROR,
        },
        // env_list: the index-th variable as "NAME=value"; -1 past the end
        48 => match sched::current_process() {
            Some(process) => {
                let entry = process.env.lock().get(a as usize).map(|(n, v)| alloc::format!("{}={}", n, v));
                entry.map_or(ERROR, |entry| string_to_user(&entry, b, c))
            }
            None => ERROR,
        },
        // time: seconds since 1970-01-01, from the hardware clock
        49 => clock::now(),
        // file_stat(path, out): out gets the size and the last-modified
        // time (two 64-bit values). Returns 0 for a file, 1 for a
        // directory, -1 if there is nothing there.
        50 => match resolve_user(a).and_then(|key| fs::stat(&key)) {
            Some((is_dir, size, modified)) => {
                let bytes = [size.to_le_bytes(), modified.to_le_bytes()].concat();
                if copy_to_user(b, &bytes) { is_dir as u64 } else { ERROR }
            }
            None => ERROR,
        },
        // proc_list: the index-th task (see `task_record`); -1 past the end
        51 => match sched::list().get(a as usize) {
            Some(task) => {
                if copy_to_user(b, &task_record(task)) { 0 } else { ERROR }
            }
            None => ERROR,
        },
        // sysinfo (see `system_record`)
        52 => {
            if copy_to_user(a, &system_record()) { 0 } else { ERROR }
        }
        // power: 0 shuts the machine down, 1 restarts it
        53 => match a {
            0 | 1 => power(a == 1),
            _ => ERROR,
        },
        // isatty: is this descriptor the console (rather than a pipe, a
        // file or a socket)?
        54 => match sched::current_process() {
            Some(process) => {
                let fds = process.fds.lock();
                fds.get(a as usize).and_then(|slot| slot.as_ref()).map_or(ERROR, |fd| fd.is_terminal() as u64)
            }
            None => ERROR,
        },
        // foreground(pids, count): the processes that Ctrl+C at the caller's
        // terminal is sent to (a shell names the pipeline it is waiting for;
        // count 0 means none)
        55 => {
            let pids: Vec<u32> = if b == 0 {
                Vec::new()
            } else {
                match user_bytes(a, b.min(32) * 4) {
                    Some(bytes) => {
                        bytes.chunks_exact(4).map(|c| u32::from_le_bytes([c[0], c[1], c[2], c[3]])).collect()
                    }
                    None => return { f.rax = ERROR; frame },
                }
            };
            let mut pids = pids;
            sched::own_only(&mut pids);
            match terminal() {
                Term::Console => sched::set_foreground(&pids),
                Term::Pty(pty) => pty.set_foreground(&pids),
            }
            0
        }
        // open(path, mode): a descriptor for reading a file (0), for writing
        // one from scratch (1; what is written becomes the file when the
        // last copy of the descriptor is closed), for adding to it (2), or
        // for reading and changing it in place (3).
        56 => match resolve_user(a) {
            Some(key) if b <= 3 => {
                let mode = [fs::Mode::Read, fs::Mode::Replace, fs::Mode::Append, fs::Mode::Change][b as usize];
                match Fd::open(&key, mode) {
                    Ok(fd) => install(fd),
                    Err(reason) => fail(reason),
                }
            }
            _ => fail("bad file name"),
        },
        // last_error: text saying why this process's last failed call failed
        57 => match sched::current_process() {
            Some(process) => {
                let reason = *process.last_error.lock();
                string_to_user(reason, a, b)
            }
            None => ERROR,
        },
        // debug: hooks for testing the kernel itself. 0 starts a kernel
        // worker thread, 1 a kernel thread that faults, 2 panics the kernel,
        // 3 uses up its stack; 4 reads and 5 runs the program's memory at b
        // without asking, as a mistake in the kernel would: that must fault.
        58 => match a {
            _ if sched::who().0 != 0 => fail("only the system can do that"),
            0 => crate::shell::start_worker() as u64,
            1 => crate::shell::start_crasher() as u64,
            2 => panic!("panic requested by process {}", sched::current_pid()),
            3 => use_all_stack(0),
            4 if memory::user_range_ok(memory::current_address_space(), b, 8, false) => unsafe { (b as *const u64).read_volatile() },
            5 if memory::user_range_ok(memory::current_address_space(), b, 8, false) => unsafe {
                core::mem::transmute::<u64, extern "C" fn() -> u64>(b)()
            },
            _ => ERROR,
        },
        // ping_send(ip, sequence): send one ICMP echo request. 0 sent,
        // -1 no adapter, -2 no address yet, -3 still finding the next hop
        // (try again shortly). With `hops` > 0 it goes over so many routers
        // at most.
        59 => match user_ip(a) {
            Some(ip) => match net::ping_try(ip, b as u16, if (1..=255).contains(&c) { c as u8 } else { 64 }) {
                Ok(true) => 0,
                Ok(false) => (-3i64) as u64,
                Err(net::PingError::NoAdapter) => ERROR,
                Err(_) => (-2i64) as u64,
            },
            None => ERROR,
        },
        // ping_reply(sequence): uptime in ms at which the answer to that
        // request arrived, or -1 if it has not. `who` (5 bytes; may be 0) gets
        // the address it came from, and 1 if that is where the request went
        // (0: a router on the way sent it back)
        60 => match net::ping_reply(a as u16) {
            Some((tick, ip, there)) if b == 0 || copy_to_user(b, &[ip[0], ip[1], ip[2], ip[3], there as u8]) => tick * 1000 / TICK_HZ,
            _ => ERROR,
        },
        // poll(fds, count, timeout_ms): fds is an array of {int fd; short
        // events; short revents}. Waits until at least one of them is ready
        // (or timeout_ms passes; -1 = no limit), fills in revents and
        // returns how many are ready (0: timed out).
        61 => {
            const POLLIN: u16 = 1;
            const POLLOUT: u16 = 4;
            const POLLHUP: u16 = 16;
            const POLLNVAL: u16 = 32;
            const POLLPROC: u16 = 64; // (fd is a process: has it ended?)
            let mut on: Vec<Wait> = Vec::new();
            let count = b.min(256);
            let Some(mut entries) = user_bytes(a, count * 8) else { return { f.rax = ERROR; frame } };
            let deadline = if (c as i64) < 0 {
                u64::MAX
            } else if resumed {
                sched::call_deadline()
            } else {
                let d = crate::timer::now_us().saturating_add(c.saturating_mul(1000));
                sched::set_call_deadline(d);
                d
            };
            let Some(process) = sched::current_process() else { return { f.rax = ERROR; frame } };
            let mut ready = 0u64;
            {
                let fds = process.fds.lock();
                for entry in entries.chunks_exact_mut(8) {
                    let fd = i32::from_le_bytes([entry[0], entry[1], entry[2], entry[3]]);
                    let wanted = u16::from_le_bytes([entry[4], entry[5]]);
                    let found = if fd < 0 { None } else { fds.get(fd as usize).and_then(|slot| slot.as_ref()) };
                    let events = match found {
                        _ if fd < 0 => 0, // a slot the caller is not using
                        _ if wanted & POLLPROC != 0 => {
                            on.push(Wait::Exit);
                            if sched::alive(fd as u32) { 0 } else { POLLPROC }
                        }
                        None => POLLNVAL,
                        Some(descriptor) => {
                            for channel in [descriptor.read_channel(), descriptor.write_channel()] {
                                if !on.contains(&channel) {
                                    on.push(channel);
                                }
                            }
                            let (readable, writable, hung_up) = descriptor.readiness();
                            let mut got = 0;
                            if readable {
                                got |= POLLIN;
                            }
                            if writable {
                                got |= POLLOUT;
                            }
                            if hung_up {
                                got |= POLLHUP;
                            }
                            got & (wanted | POLLHUP)
                        }
                    };
                    entry[6..8].copy_from_slice(&events.to_le_bytes());
                    if events != 0 {
                        ready += 1;
                    }
                }
            }
            if ready == 0 && crate::timer::now_us() < deadline {
                // Nothing yet: wait for one of them to change, then look again.
                let recheck = arch::ticks() + 100;
                f.rip -= 2;
                sched::block_poll(on, seen, recheck, deadline);
                return sched::schedule(frame, sched::Why::Turn);
            }
            if copy_to_user(a, &entries) { ready } else { ERROR }
        }
        // pty_open(int fds[2]): a new pseudo-terminal. fds[0] is the
        // terminal end, fds[1] the end to give a program.
        62 => {
            let (master, slave) = Pty::create();
            let m = install(master);
            let s = install(slave);
            let bytes = [(m as i32).to_le_bytes(), (s as i32).to_le_bytes()].concat();
            if m != ERROR && s != ERROR && copy_to_user(a, &bytes) {
                0
            } else {
                if let Some(process) = sched::current_process() {
                    // (They may be gone already: another of its threads, or
                    // the end of the program, can empty the table meanwhile.)
                    let closed: Vec<Option<Fd>> = {
                        let mut fds = process.fds.lock();
                        [m, s].iter().map(|&n| fds.get_mut(n as usize).and_then(|slot| slot.take())).collect()
                    };
                    drop(closed);
                }
                ERROR
            }
        }
        // pty_resize(fd, cols, rows): the size programs in it are told
        63 => match sched::current_process() {
            Some(process) => {
                let pty = match process.fds.lock().get(a as usize).and_then(|slot| slot.as_ref()) {
                    Some(Fd::PtyMaster(pty)) | Some(Fd::PtySlave(pty)) => Some(pty.clone()),
                    _ => None,
                };
                match pty {
                    Some(pty) => {
                        pty.set_size(b as u16, c as u16);
                        0
                    }
                    None => ERROR,
                }
            }
            None => ERROR,
        },
        // display_open(info, above): take over the screen (above = 1, for the
        // system: even from the program that has it, until this one is done). The framebuffer is
        // mapped into the caller, `info` gets its address and layout (see
        // display::Info), and the returned descriptor delivers key and
        // mouse events. Closing it (or exiting) gives the screen back.
        65 => match sched::current_process() {
            Some(_) if b == 1 && sched::who().0 != 0 => fail("only the system can do that"),
            Some(process) => match crate::display::acquire(sched::current_pid(), process, b == 1) {
                Ok(info) => {
                    let mut bytes = alloc::vec::Vec::with_capacity(32);
                    bytes.extend_from_slice(&info.address.to_le_bytes());
                    for value in [info.width, info.height, info.stride, info.format] {
                        bytes.extend_from_slice(&value.to_le_bytes());
                    }
                    bytes.extend_from_slice(&info.x.to_le_bytes());
                    bytes.extend_from_slice(&info.y.to_le_bytes());
                    let handle = Arc::new(crate::display::Handle { above: b == 1 }); // (dropped, it gives the screen back)
                    if copy_to_user(a, &bytes) { install(Fd::Display(handle)) } else { ERROR }
                }
                Err(reason) => fail(reason),
            },
            None => ERROR,
        },
        // local_listen(name): be the server for that name; returns a
        // descriptor to accept connections on
        66 => match user_name(a).map(|name| crate::local::listen(&name)) {
            Some(Ok(listener)) => install(Fd::Listener(listener)),
            Some(Err(reason)) => fail(reason),
            None => fail("bad name"),
        },
        // local_connect(name): connect to the server for that name
        67 => match user_name(a).map(|name| crate::local::connect(&name)) {
            Some(Ok(stream)) => install(stream),
            Some(Err(reason)) => fail(reason),
            None => fail("bad name"),
        },
        // local_accept(fd): wait for the next client; returns its descriptor
        68 => {
            let listener = sched::current_process().and_then(|process| {
                match process.fds.lock().get(a as usize).and_then(|slot| slot.as_ref()) {
                    Some(Fd::Listener(listener)) => Some(listener.clone()),
                    _ => None,
                }
            });
            match listener {
                Some(listener) => match listener.accept() {
                    Some(stream) => install(stream),
                    None => retry!(listener.channel()),
                },
                None => fail("not a listening descriptor"),
            }
        }
        // shm_close(address): unmap a shared memory object mapped with
        // shm_open. It is freed once nobody has it and its name is unlinked.
        69 => match sched::current_process() {
            Some(process) => {
                let found = {
                    let mut shared = process.shared.lock();
                    shared.iter().position(|(at, _)| *at == a).map(|i| shared.remove(i))
                };
                match found {
                    Some((address, object)) => {
                        shm::unmap(&object, process.space, address);
                        0
                    }
                    None => fail("nothing is mapped there"),
                }
            }
            None => ERROR,
        },
        // pty_foreground(fd, pids, count): for a terminal program that runs
        // something without a shell in between, which would normally do
        // this: the processes Ctrl+C typed at the pty, and hanging it up,
        // are sent to. `fd` is either end of the pty.
        70 => {
            let pty = sched::current_process().and_then(|process| {
                match process.fds.lock().get(a as usize).and_then(|slot| slot.as_ref()) {
                    Some(Fd::PtyMaster(pty)) | Some(Fd::PtySlave(pty)) => Some(pty.clone()),
                    _ => None,
                }
            });
            match (pty, user_bytes(b, c.min(32) * 4)) {
                (Some(pty), Some(bytes)) => {
                    let mut pids: Vec<u32> =
                        bytes.chunks_exact(4).map(|c| u32::from_le_bytes([c[0], c[1], c[2], c[3]])).collect();
                    sched::own_only(&mut pids);
                    pty.set_foreground(&pids);
                    0
                }
                _ => fail("not a pseudo-terminal"),
            }
        }
        // getrandom(buf, len): random bytes suitable for encryption keys
        71 => {
            let mut bytes = alloc::vec![0u8; b.min(4096) as usize];
            crate::random::fill(&mut bytes);
            if copy_to_user(a, &bytes) { bytes.len() as u64 } else { ERROR }
        }
        // spawn_fds(cmdline, in, out, err): spawn, also choosing standard error
        64 => match user_string(a, exec::COMMAND_MAX) {
            Some(cmdline) => spawn(&cmdline, b as i64, c as i64, d as i64),
            None => ERROR,
        },
        // sound(what, ...): streams of 16-bit stereo samples (see sound.rs).
        // open(rate); then with a stream's number: write(samples, count),
        // waiting(), pause(on), clear(), close(); record(microphone) gives the
        // number of a recording, with take(samples, count) and close()
        72 => {
            let answer = match a {
                0 => sound::open(b),
                1 => sound::room(b).and_then(|room| {
                    let count = d.min(room as u64);
                    user_bytes(c, count * 4).and_then(|bytes| sound::write(b, &bytes))
                }),
                2 => sound::waiting(b),
                3 => sound::pause(b, c != 0),
                4 => sound::clear(b),
                5 => sound::close(b),
                6 => sound::queued(b),
                7 => sound::record(b != 0),
                8 => sound::recorded(b).and_then(|there| {
                    let bytes = sound::take(b, there.min(d as usize))?;
                    if copy_to_user(c, &bytes) { Some(bytes.len() as u64 / 4) } else { None }
                }),
                _ => None,
            };
            answer.unwrap_or(ERROR)
        }
        // proc_memory(pid): bytes of memory a program has to itself
        74 => match sched::process(a as u32) {
            Some(process) => memory::address_space_size(process.space),
            None => fail("no such program"),
        },
        // memory of programs (see procmem.rs); pid 0 is the caller
        75 => {
            let answer = match a {
                0 => procmem::copy(b, c, d, e.min(MAX_IO), false), // read(pid, address, buffer, length)
                1 => procmem::copy(b, c, d, e.min(MAX_IO), true),  // write(pid, address, buffer, length)
                2 => procmem::give(b, c, d),                       // more(pid, length, rights)
                3 => procmem::protect(b, c, d, e),                 // rights(pid, address, length, rights)
                4 => procmem::view(b, c, d),                       // view(pid, address, length)
                5 => procmem::unview(b),                           // unview(address)
                6 => procmem::thread(b, c, d),                     // thread(pid, function, argument)
                8 => procmem::base(b),                             // base(pid)
                7 => procmem::region(b, c).and_then(|r| if copy_to_user(d, &r) { Ok(0) } else { Err("bad buffer") }),
                _ => Err("no such call"),
            };
            answer.unwrap_or_else(fail)
        }
        // rename(from, to, how): files and directories. 0: nothing may be at
        // `to`; 1: a file there is replaced; 2: set_time(path, seconds)
        73 if c == 2 => match resolve_user(a) {
            Some(path) => fs::set_time(&path, b).map_or_else(fail, |_| 0),
            None => fail("bad file name"),
        },
        73 => match (resolve_user(a), resolve_user(b)) {
            (Some(from), Some(to)) => match fs::rename(&from, &to, c == 1) {
                Ok(()) => 0,
                Err(reason) => fail(reason),
            },
            _ => fail("bad file name"),
        },
        // file_seek(fd, offset, from): 0 from the start, 1 from here, 2 from
        // the end; returns the new place
        76 => match file_of(a) {
            Some(FileOf::Open(file)) => file.seek(b as i64, c).unwrap_or_else(fail),
            Some(FileOf::Data(length, position)) => {
                let base = [0, position, length].get(c as usize).copied().unwrap_or(0);
                match base.checked_add_signed(b as i64) {
                    Some(at) => {
                        if let Some(process) = sched::current_process() {
                            if let Some(Some(Fd::Data { position, .. })) = process.fds.lock().get_mut(a as usize) {
                                *position = at as usize;
                            }
                        }
                        at
                    }
                    None => fail("that is before the start of the file"),
                }
            }
            None => fail("that is not a file"),
        },
        // file_truncate(fd, size); -1: a file being written from scratch is
        // given up, and the old one stays
        77 => match file_of(a) {
            Some(FileOf::Open(file)) if b == u64::MAX => {
                file.abandon();
                0
            }
            Some(FileOf::Open(file)) => file.truncate(b).map_or_else(fail, |_| 0),
            _ => fail("that is not a file that can be changed"),
        },
        // sync: wait until all changes are on the disk
        78 => fs::sync().map_or_else(fail, |_| 0),
        // time_us: microseconds since boot
        79 => crate::timer::now_us(),
        // sleep_until_us
        80 => {
            f.rax = 0;
            if a > crate::timer::now_us() {
                sched::sleep_current(a);
                return sched::schedule(frame, sched::Why::Turn);
            }
            0
        }
        // word_wait(address, value, timeout_us): sleep for as long as the
        // 4 bytes there hold `value`, until word_wake is called for them
        // (or something else happens: look again after it). 0, or -1 if the
        // time is up (-1: no limit).
        82 => {
            let space = memory::current_address_space();
            let deadline = if (c as i64) < 0 {
                u64::MAX
            } else if resumed {
                sched::call_deadline()
            } else {
                let d = crate::timer::now_us().saturating_add(c);
                sched::set_call_deadline(d);
                d
            };
            let mut now = [0u8; 4];
            match memory::reach(space, a) {
                Some(place) if a % 4 == 0 && memory::copy_from(space, a, &mut now) => {
                    if crate::timer::now_us() >= deadline {
                        ERROR
                    } else if resumed || u32::from_le_bytes(now) != b as u32 {
                        0
                    } else {
                        f.rip -= 2;
                        sched::block_until_us(Wait::Word(place), seen, u64::MAX, deadline);
                        return sched::schedule(frame, sched::Why::Turn);
                    }
                }
                _ => fail("that is no number in memory"),
            }
        }
        // word_wake(address, count): wake up to `count` that wait there
        83 => match memory::reach(memory::current_address_space(), a) {
            Some(place) => sched::wake_word(place, b as usize) as u64,
            None => ERROR,
        },
        // priority: of a process (0: the caller): what=0 get, 1 set to
        // `c`, 2 the user looks at it now. Its niceness + 20.
        81 => {
            let pid = if a == 0 { sched::current_pid() } else { a as u32 };
            let allowed = b == 0 || sched::process(pid).map_or(true, |p| sched::may_touch(&p));
            if b == 2 && allowed {
                sched::set_front(a as u32);
            }
            let set = (b == 1).then_some((c as i64).clamp(-20, 19) as i8);
            match sched::nice(pid, set.filter(|_| allowed)) {
                Some(_) if !allowed && b == 1 => fail("that is somebody else's program"),
                Some(nice) => (nice + 20) as u64,
                None => fail("no such program"),
            }
        }
        84 => about_file(a, b, c, d),
        // identity(what, a, b): 0 whom the caller works for (user, and its
        // group times 2^32), 1 whom the program that started it does, 2 the
        // user of program a, 3 work for user a and group b from now on, for
        // good (only the system can), 4 end all programs of user a
        85 => match a {
            0 => {
                let (user, group) = sched::who();
                user as u64 | (group as u64) << 32
            }
            1 => sched::current_process().map_or(ERROR, |p| p.origin.load(core::sync::atomic::Ordering::Relaxed) as u64),
            // (whole numbers: 1 << 32 is not user 0)
            2..=4 if b > u32::MAX as u64 || c > u32::MAX as u64 => ERROR,
            2 => sched::process(b as u32).map_or(ERROR, |p| p.user.load(core::sync::atomic::Ordering::Relaxed) as u64),
            3 => match sched::current_process() {
                Some(p) if sched::who().0 == 0 => {
                    use core::sync::atomic::Ordering::Relaxed;
                    p.group.store(c as u32, Relaxed);
                    p.origin.store(b as u32, Relaxed);
                    p.user.store(b as u32, Relaxed);
                    0
                }
                _ => fail("only the system can do that"),
            },
            4 if b != 0 && (sched::who().0 == 0 || sched::who().0 as u64 == b) => {
                for pid in sched::programs_of(b as u32) {
                    if sched::process(pid).is_some_and(|p| sched::may_touch(&p)) {
                        let _ = sched::kill(pid);
                    }
                }
                0
            }
            // Who is at the other end of a local connection.
            5 => sched::current_process().map_or(ERROR, |p| match p.fds.lock().get(b as usize) {
                Some(Some(Fd::Stream { peer, .. })) => *peer as u64,
                _ => ERROR,
            }),
            _ => ERROR,
        },
        // file_watch(path, deep): a descriptor that says what changes in this
        // folder (deep: and in those in it); see watch.rs
        86 => match resolve_user(a) {
            Some(key) => match fs::watch(&key, b != 0) {
                Ok(fd) => install(fd),
                Err(reason) => fail(reason),
            },
            None => fail("bad file name"),
        },
        // jobs, for shells. 0: every program this one starts from now on is
        // a job of its own (b: or no longer). 1: this program is not part of
        // the job it was started in. 2: the processes Ctrl+C goes to now
        // (pids, how many fit); returns how many there are. 3: stop the
        // caller's own job, as Ctrl+Z would
        87 => match a {
            0 => {
                sched::lead_jobs(b != 0);
                0
            }
            1 => {
                sched::leave_job();
                0
            }
            3 => {
                if !sched::stop_own_job() {
                    return { f.rax = fail("there is no shell with jobs"); frame };
                }
                f.rax = 0;
                return sched::schedule(frame, sched::Why::Turn);
            }
            2 => {
                let pids = match terminal() {
                    Term::Console => sched::foreground().pids,
                    Term::Pty(pty) => pty.foreground().pids,
                };
                let bytes: Vec<u8> = pids.iter().take(c.min(32) as usize).flat_map(|pid| pid.to_le_bytes()).collect();
                if copy_to_user(b, &bytes) { bytes.len() as u64 / 4 } else { ERROR }
            }
            _ => ERROR,
        },
        _ => ERROR,
    };
    // Something had to come from the disk first: run the call again when it
    // is there. (Nothing was changed yet.)
    if fs::take_waiting() {
        f.rax = number;
        retry!(Wait::Disk);
    }
    frame
}
