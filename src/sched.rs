//! Preemptive scheduler for kernel threads and user processes, on one or
//! many CPUs.
//!
//! Every task owns a kernel stack. When an interrupt arrives, the entry stub
//! saves the full CPU state onto that stack and passes a pointer to it here;
//! `schedule` remembers that pointer and returns another task's saved
//! pointer, which the stub then restores. That is the whole context switch.
//!
//! A user process is one or more such tasks (its threads) sharing an address
//! space. A thread's saved frame returns to ring 3, and the CPU switches to
//! the thread's kernel stack (via the TSS) whenever an interrupt or system
//! call pulls it back into the kernel.
//!
//! All CPUs share one list of tasks. Each CPU's timer interrupt calls
//! `schedule`, which picks the next ready task that no other CPU is running.
//! The scheduler lock stays held until the CPU has actually left the old
//! task's stack (see `finish_switch`), so two CPUs can never be on one stack.

use alloc::boxed::Box;
use alloc::string::String;
use alloc::sync::Arc;
use alloc::vec;
use alloc::vec::Vec;
use core::arch::asm;
use core::sync::atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering};

use crate::arch::{self, Frame, FX_AREA, KERNEL_CS, KERNEL_DS, MAX_CPUS, TICK_HZ, USER_CS, USER_DS};
use crate::memory::{self, PAGE};
use crate::pipe::FdTable;
use crate::shm::Shm;
use crate::sync::IrqLock;


/// Thread stacks sit below this address, 1 MiB apart, 256 KiB each.
const THREAD_STACK_SPACING: u64 = 0x10_0000;
const THREAD_STACK_PAGES: u64 = 240; // (promised: see memory.rs)
const MAX_THREADS: usize = 256; // at the same time, in one process

#[derive(Clone, Copy, PartialEq)]
pub enum State {
    Ready,
    Running,
    Sleeping,
    /// Waiting for something to happen (see `Wait`); woken by `wake`.
    Blocked,
    Dead,
}

/// What a blocked task is waiting for. Whoever makes that thing happen
/// calls `wake` with the same value.
#[derive(Clone, Copy, PartialEq, Eq, Debug)]
pub enum Wait {
    /// A key from the keyboard or serial port.
    Input,
    /// Data, room or a hang-up on one particular pipe (its address).
    Pipe(usize),
    /// Some process or thread finishing.
    Exit,
    /// Anything changing in the network stack.
    Net,
    /// Work for the network's own thread.
    NetWork,
    /// Something coming from the RDX disk, or being saved to it.
    Disk,
    /// Work for the thread that owns the disk.
    DiskWork,
    /// Several things at once (the poll system call): those in the task's list.
    Poll,
    /// A number in memory being changed (its physical address): the locks
    /// between threads, and between programs that share memory.
    Word(u64),
}

/// Signals a process can be sent. A process with a handler installed gets
/// to run it; otherwise (and always for KILL) the process is ended.
pub const SIGHUP: u32 = 1;
pub const SIGINT: u32 = 2;
pub const SIGKILL: u32 = 9;
pub const SIGTERM: u32 = 15;
/// Stopped programs keep everything they have, but do not run until they
/// are told to go on.
pub const SIGCONT: u32 = 18;
pub const SIGSTOP: u32 = 19;
/// The same as SIGSTOP, from the keyboard (Ctrl+Z).
pub const SIGTSTP: u32 = 20;

/// A blocked task is looked at again after this long even if nobody woke
/// it: a safety net, not the mechanism.
const BLOCK_RECHECK_TICKS: u64 = 100;

/// Counts every `wake`. A task about to block passes the value it read
/// before checking its condition; if the count has moved since, something
/// happened in between and it must check again instead of sleeping.
static EVENTS: AtomicU64 = AtomicU64::new(0);

/// How many signals are waiting to be delivered, system-wide. Lets the
/// interrupt exit path skip the scheduler lock when there are none.
static SIGNALS_PENDING: AtomicU32 = AtomicU32::new(0);

/// Per CPU: its local APIC ID, for sending it interrupts.
static APIC_IDS: [AtomicU32; MAX_CPUS] = [const { AtomicU32::new(0) }; MAX_CPUS];
/// Per CPU: a reschedule interrupt is already on its way.
static KICKED: [AtomicBool; MAX_CPUS] = [const { AtomicBool::new(false) }; MAX_CPUS];
static CPUS: AtomicU32 = AtomicU32::new(1);

/// Register state put aside while a signal handler runs.
struct SavedContext {
    frame: Frame,
    fx: [u8; FX_AREA],
}

/// What the threads of one process share.
pub struct Process {
    /// Address space (physical address of the top-level page table).
    pub space: u64,
    /// Where its parts are in it.
    pub layout: crate::exec::Layout,
    /// Current end of the heap, grown with the sbrk system call.
    pub brk: IrqLock<u64>,
    /// Open file descriptors: standard input/output, pipes, files.
    pub fds: IrqLock<FdTable>,
    /// Shared memory objects mapped into this process (kept alive by it).
    pub shared: IrqLock<Vec<(u64, Arc<Shm>)>>,
    /// Where the next shared memory mapping will go.
    pub shm_next: AtomicU64,
    /// Current working directory, as a filesystem key (root is the empty
    /// string). File paths from this process are resolved against it.
    pub cwd: IrqLock<String>,
    /// Environment variables, inherited by the programs it starts.
    pub env: IrqLock<Vec<(String, String)>>,
    /// Address of the function to call when a signal arrives (0: none, so
    /// signals end the process).
    pub signal_handler: AtomicU64,
    /// Which signals its handler cares about (bit n = signal n). Only asked
    /// for SIGCONT and SIGTSTP: a program that knows nothing of them is not
    /// disturbed.
    pub signals_wanted: AtomicU32,
    /// The job it belongs to: the process ID of the one an interactive shell
    /// started, which all it starts in turn belong to as well (0: none).
    pub job: AtomicU32,
    /// It is such a shell: every program it starts is a job of its own.
    pub leads: AtomicBool,
    /// Why the process's last failed system call failed, for error messages.
    pub last_error: IrqLock<&'static str>,
    /// The file it named last (for the list of what was refused, see guard.rs).
    pub last_path: IrqLock<String>,
    threads: IrqLock<ThreadStacks>,
    /// Other programs' memory it has in its address space, and the program
    /// that last changed this one's (see procmem.rs).
    pub views: IrqLock<Vec<crate::procmem::View>>,
    pub changed_by: IrqLock<String>,
    /// The program's file, and the command line it was started with.
    pub file: String,
    pub command: String,
    /// Whom it works for: user and group (0: the system itself).
    pub user: AtomicU32,
    /// Whom the program that started it works for. (Not the same for those
    /// few that always run as the system, see exec::TRUSTED.)
    pub origin: AtomicU32,
    pub group: AtomicU32,
}

/// The places for threads' stacks: a finished thread's is used again.
struct ThreadStacks {
    used: [bool; MAX_THREADS],
    /// The physical address of each stack's top page, once it is mapped.
    top_page: Vec<u64>,
}

impl Process {
    /// Does its handler care about this signal?
    fn wants(&self, signal: u32) -> bool {
        self.signal_handler.load(Ordering::Relaxed) != 0 && self.signals_wanted.load(Ordering::Relaxed) & (1 << signal) != 0
    }
}

impl Drop for Process {
    fn drop(&mut self) {
        // Runs when the last thread has been reaped, so no CPU is using it.
        memory::free_address_space(self.space);
    }
}

#[derive(Clone, Copy, PartialEq)]
enum Stopped {
    No,
    /// Somebody said so.
    Told,
    /// It wants to read from the terminal, which another job has now.
    WantsInput,
}

/// Who has a terminal.
#[derive(Clone)]
pub struct Foreground {
    /// The processes Ctrl+C goes to.
    pub pids: Vec<u32>,
    /// The jobs Ctrl+Z stops: the others of `lead` may not read from here.
    jobs: Vec<u32>,
    /// The shell that said which these are (0: none).
    lead: u32,
}

struct Task {
    /// Unique per task: the thread ID.
    id: u32,
    /// The ID of the process's first thread; shared by all its threads.
    pid: u32,
    name: String,
    state: State,
    frame: usize,
    wake_at: u64,
    /// What a Blocked task is waiting for.
    waiting: Option<Wait>,
    /// The same for `Wait::Poll`.
    polls: Vec<Wait>,
    /// Signals not yet delivered (bit n = signal n).
    signals: u32,
    /// It does not run for now (see SIGSTOP).
    stopped: Stopped,
    /// The interrupted state, while this task is inside a signal handler.
    in_handler: Option<Box<SavedContext>>,
    /// The task's last system call could not finish and is set to run
    /// again (see `block_current`). Cleared when the next call starts.
    retrying: bool,
    /// When a waiting system call with a time limit gives up (in
    /// microseconds since boot).
    deadline: u64,
    /// While it sleeps or waits: wake it at this moment exactly (in
    /// microseconds; u64::MAX: only as `wake_at` says), and the CPU whose
    /// timer sees to that.
    fine_at: u64,
    fine_cpu: usize,
    /// While it runs: since when (all of these in microseconds).
    since: u64,
    cpu_us: u64,
    /// What it has had, by which its next turn is decided (see `Why`).
    vtime: u64,
    /// -20 (matters most) to 19.
    nice: i8,
    /// When the task was created, in ticks since boot.
    started: u64,
    /// None for kernel threads, which all share the kernel's address space.
    process: Option<Arc<Process>>,
    /// Which of its process's thread stacks it runs on.
    stack_place: Option<usize>,
    /// The CPU this task is on right now, if any.
    on_cpu: Option<usize>,
    /// Per-CPU idle tasks run only when nothing else can.
    idle: bool,
    kstack_top: u64,
    _kstack: Option<memory::KernelStack>,
}

/// Why the scheduler is called.
#[derive(Clone, Copy, PartialEq)]
pub enum Why {
    /// The running task has had its turn, or something more urgent may be
    /// there: it goes on if it is still the one with the best claim.
    Turn,
    /// It has nothing to do now: anything else goes first.
    Yield,
}

// Who runs next: the task that has had the least so far. `vtime` counts the
// microseconds each has run, and goes slower for one that matters more, so
// that it gets more. A task that slept does not collect a claim for all
// that time, only a small lead: enough to go before the busy ones at once.
// Nobody is ever shut out altogether, however unimportant.

/// A task that wakes up is put this far ahead of the one furthest behind.
const LEAD_US: u64 = 6_000;
/// It takes the processor from one that is ahead of it by more than this.
const WORTH_US: u64 = 1_000;
/// The program the user is looking at counts this many times as much.
const FRONT: u64 = 3;
/// How much a niceness of -20 to 19 counts: each step a fifth less.
const WEIGHTS: [u64; 40] = {
    let mut table = [1024u64; 40];
    let mut i = 20;
    while i > 0 {
        i -= 1;
        table[i] = table[i + 1] * 5 / 4;
    }
    i = 21;
    while i < 40 {
        table[i] = table[i - 1] * 4 / 5;
        i += 1;
    }
    table
};

struct Scheduler {
    /// What the task furthest behind has had (only ever grows).
    vmin: u64,
    /// The process whose window has the keyboard (0: none).
    front: u32,
    tasks: Vec<Task>,
    current: [u32; MAX_CPUS],
    idle: [u32; MAX_CPUS],
    next_id: u32,
}

impl Task {
    /// It has something to do again.
    fn ready(&mut self, vmin: u64) {
        self.state = State::Ready;
        self.waiting = None;
        self.vtime = self.vtime.max(vmin.saturating_sub(LEAD_US));
    }

    /// Waiting for a processor?
    fn can_run(&self) -> bool {
        !self.idle && self.state == State::Ready && self.on_cpu.is_none() && self.stopped == Stopped::No
    }

    fn job(&self) -> u32 {
        self.process.as_ref().map_or(0, |p| p.job.load(Ordering::Relaxed))
    }
}

impl Scheduler {
    fn index_of(&self, id: u32) -> Option<usize> {
        self.tasks.iter().position(|t| t.id == id)
    }

    /// The task running on the calling CPU.
    fn current(&mut self) -> &mut Task {
        let id = self.current[arch::cpu_id()];
        let i = self.index_of(id).expect("current task vanished");
        &mut self.tasks[i]
    }

    /// Mark every live thread of a process dead. Returns how many there were.
    fn kill_process(&mut self, pid: u32) -> usize {
        let mut count = 0;
        for t in self.tasks.iter_mut() {
            if t.pid == pid && t.state != State::Dead && !t.idle {
                t.state = State::Dead;
                count += 1;
            }
        }
        if count > 0 {
            self.wake(Wait::Exit);
        }
        count
    }

    /// Make every task blocked on `on` runnable again.
    fn wake(&mut self, on: Wait) {
        EVENTS.fetch_add(1, Ordering::SeqCst);
        self.wake_some(on, usize::MAX);
    }

    /// The same for the first `most` of them. How many there were.
    fn wake_some(&mut self, on: Wait, most: usize) -> usize {
        let mut woke = 0;
        for t in self.tasks.iter_mut() {
            if woke < most && t.state == State::Blocked && (t.waiting == Some(on) || t.waiting == Some(Wait::Poll) && t.polls.contains(&on)) {
                t.ready(self.vmin);
                woke += 1;
            }
        }
        self.nudge(woke);
        woke
    }

    /// How much a task counts.
    fn weight(&self, t: &Task) -> u64 {
        WEIGHTS[(t.nice + 20) as usize] * if t.pid == self.front { FRONT } else { 1 }
    }

    fn weight_of_current(&mut self) -> u64 {
        let i = self.index_of(self.current[arch::cpu_id()]).expect("current task vanished");
        self.weight(&self.tasks[i])
    }

    /// Up to `count` tasks just became runnable: have idle CPUs pick them up,
    /// or the CPU whose task has the least claim to it.
    fn nudge(&mut self, count: usize) {
        if count == 0 || self.kick_idle(count) == 0 {
            return;
        }
        let Some(best) = self.tasks.iter().filter(|t| t.can_run()).map(|t| t.vtime).min() else { return };
        let now = crate::timer::now_us();
        let mut worst: Option<(usize, u64)> = None;
        for cpu in 0..CPUS.load(Ordering::Relaxed) as usize {
            if self.current[cpu] == self.idle[cpu] {
                continue; // (told already)
            }
            let Some(i) = self.index_of(self.current[cpu]) else { continue };
            let t = &self.tasks[i];
            let had = t.vtime + now.saturating_sub(t.since) * 1024 / self.weight(t);
            if worst.map_or(true, |(_, most)| had > most) {
                worst = Some((cpu, had));
            }
        }
        if let Some((cpu, had)) = worst {
            // (To this CPU too: it comes when the interrupt or call is over.)
            if had > best + WORTH_US && !KICKED[cpu].swap(true, Ordering::Relaxed) {
                crate::timer::send_ipi(APIC_IDS[cpu].load(Ordering::Relaxed), crate::timer::VEC_RESCHEDULE as u32);
            }
        }
    }

    /// Up to `count` tasks just became runnable: nudge that many idle CPUs
    /// so they pick them up now rather than at their next timer tick. How
    /// many are left without one.
    fn kick_idle(&mut self, mut count: usize) -> usize {
        let me = arch::cpu_id();
        let cpus = CPUS.load(Ordering::Relaxed) as usize;
        for cpu in 0..cpus {
            if count == 0 {
                break;
            }
            if cpu != me && self.current[cpu] == self.idle[cpu] && !KICKED[cpu].swap(true, Ordering::Relaxed) {
                crate::timer::send_ipi(APIC_IDS[cpu].load(Ordering::Relaxed), crate::timer::VEC_RESCHEDULE as u32);
                count -= 1;
            }
        }
        count
    }

    /// Stop the programs that `whom` picks. How many threads that were.
    fn stop(&mut self, how: Stopped, whom: impl Fn(&Task) -> bool) -> usize {
        let me = arch::cpu_id();
        let mut count = 0;
        for t in self.tasks.iter_mut().filter(|t| t.process.is_some() && t.state != State::Dead && whom(t)) {
            t.stopped = how;
            count += 1;
            // (On another CPU: it is interrupted, and then not chosen again.)
            if let Some(cpu) = t.on_cpu.filter(|&cpu| cpu != me && !KICKED[cpu].swap(true, Ordering::Relaxed)) {
                crate::timer::send_ipi(APIC_IDS[cpu].load(Ordering::Relaxed), crate::timer::VEC_RESCHEDULE as u32);
            }
        }
        if count > 0 {
            self.wake(Wait::Exit); // (the shell that waits for them)
        }
        count
    }

    /// Let those that `whom` picks go on. How many threads that were.
    fn go_on(&mut self, whom: impl Fn(&Task) -> bool) -> usize {
        let (mut count, mut ready) = (0, 0);
        let mut tell = Vec::new();
        for t in self.tasks.iter_mut().filter(|t| t.process.is_some() && t.state != State::Dead && whom(t)) {
            count += 1;
            if core::mem::replace(&mut t.stopped, Stopped::No) == Stopped::No {
                continue;
            }
            if t.state == State::Ready {
                t.vtime = t.vtime.max(self.vmin.saturating_sub(LEAD_US));
                ready += 1;
            }
            if t.id == t.pid && t.process.as_ref().is_some_and(|p| p.wants(SIGCONT)) {
                tell.push(t.pid);
            }
        }
        self.nudge(ready);
        for pid in tell {
            self.deliver(pid, SIGCONT); // (to draw its screen again, say)
        }
        count
    }

    /// Is this process there, and stopped?
    fn is_stopped(&self, pid: u32) -> bool {
        let mut threads = self.tasks.iter().filter(|t| t.pid == pid && t.state != State::Dead).peekable();
        threads.peek().is_some() && threads.all(|t| t.stopped != Stopped::No)
    }

    /// Send a signal to a process. Returns false if there is no such live
    /// user process.
    fn signal(&mut self, pid: u32, signal: u32) -> bool {
        match signal {
            SIGCONT => self.go_on(|t| t.pid == pid) > 0,
            SIGTSTP if self.tasks.iter().any(|t| t.pid == pid && t.process.as_ref().is_some_and(|p| p.wants(SIGTSTP))) => {
                self.deliver(pid, signal)
            }
            SIGSTOP | SIGTSTP => self.stop(Stopped::Told, |t| t.pid == pid) > 0,
            _ => self.deliver(pid, signal),
        }
    }

    fn deliver(&mut self, pid: u32, signal: u32) -> bool {
        let Some(process) =
            self.tasks.iter().find(|t| t.pid == pid && t.state != State::Dead).and_then(|t| t.process.clone())
        else {
            return false;
        };
        if signal == SIGKILL || process.signal_handler.load(Ordering::Relaxed) == 0 {
            self.kill_process(pid);
            return true;
        }
        // The process's first thread handles it if it is still around.
        let main = self.tasks.iter().position(|t| t.pid == pid && t.state != State::Dead && t.id == pid);
        let any = self.tasks.iter().position(|t| t.pid == pid && t.state != State::Dead);
        if let Some(i) = main.or(any) {
            let t = &mut self.tasks[i];
            if t.signals & (1 << signal) == 0 {
                t.signals |= 1 << signal;
                SIGNALS_PENDING.fetch_add(1, Ordering::SeqCst);
            }
            // Interrupt whatever it was waiting for.
            if matches!(t.state, State::Blocked | State::Sleeping) {
                t.ready(self.vmin);
                self.nudge(1);
            }
        }
        true
    }
}

static SCHED: IrqLock<Option<Scheduler>> = IrqLock::new(None);

const NOT_PENDING: AtomicBool = AtomicBool::new(false);
/// Per CPU: `schedule` left the lock held; `finish_switch` must release it.
static UNLOCK_PENDING: [AtomicBool; MAX_CPUS] = [NOT_PENDING; MAX_CPUS];

/// Who has the keyboard and the text screen.
static FOREGROUND: IrqLock<Foreground> = IrqLock::new(Foreground::new());
/// (process id, exit code) of recently finished processes, oldest first.
static EXIT_CODES: IrqLock<Vec<(u32, i64)>> = IrqLock::new(Vec::new());

fn record_exit(pid: u32, code: i64) {
    let mut codes = EXIT_CODES.lock();
    if codes.len() >= 64 {
        codes.remove(0);
    }
    codes.push((pid, code));
}

fn idle_task(id: u32, cpu: usize) -> Task {
    Task {
        id,
        pid: id,
        name: alloc::format!("idle/{}", cpu),
        state: State::Running,
        frame: 0,
        wake_at: 0,
        waiting: None,
        polls: Vec::new(),
        signals: 0,
        stopped: Stopped::No,
        in_handler: None,
        retrying: false,
        deadline: 0,
        fine_at: u64::MAX,
        fine_cpu: 0,
        since: crate::timer::now_us(),
        cpu_us: 0,
        vtime: 0,
        nice: 0,
        started: arch::ticks(),
        process: None,
        stack_place: None,
        on_cpu: Some(cpu),
        idle: true,
        kstack_top: 0, // runs on its boot stack and never enters ring 3
        _kstack: None,
    }
}

/// Turn the currently running boot code into task 0, CPU 0's idle task.
pub fn init() {
    APIC_IDS[0].store(crate::timer::local_id(), Ordering::Relaxed);
    *SCHED.lock() =
        Some(Scheduler { vmin: 0, front: 0, tasks: vec![idle_task(0, 0)], current: [0; MAX_CPUS], idle: [0; MAX_CPUS], next_id: 1 });
}

/// The same for a secondary CPU: its start-up code becomes its idle task.
pub fn adopt_idle() {
    let mut guard = SCHED.lock();
    let s = guard.as_mut().expect("scheduler not initialised");
    let cpu = arch::cpu_id();
    let id = s.next_id;
    s.next_id += 1;
    s.tasks.push(idle_task(id, cpu));
    s.current[cpu] = id;
    s.idle[cpu] = id;
    APIC_IDS[cpu].store(crate::timer::local_id(), Ordering::Relaxed);
    CPUS.fetch_max(cpu as u32 + 1, Ordering::Relaxed);
}

/// Saved floating point registers as a program is to find them at its start.
unsafe fn clean_registers(fx: *mut u8) {
    fx.write_bytes(0, FX_AREA);
    (fx as *mut u16).write_unaligned(0x037F);
    (fx.add(24) as *mut u32).write_unaligned(0x1F80);
}

extern "sysv64" fn task_entry(entry: usize) -> ! {
    let entry: fn() = unsafe { core::mem::transmute(entry) };
    entry();
    exit()
}

/// What a new task belongs to.
#[derive(PartialEq)]
enum Job {
    /// What its process says already.
    Same,
    /// The new program is one of its own.
    Own,
}

/// Allocate a kernel stack and lay out an initial saved frame on it, so the
/// first "return" into this task starts it running at `template.rip`.
/// `pid` 0 means "a new process whose ID is this task's ID".
fn create(name: &str, pid: u32, process: Option<Arc<Process>>, stack_place: Option<usize>, template: Frame, job: Job) -> u32 {
    let stack = memory::KernelStack::new().expect("no room for another kernel stack");
    let top = stack.top() as usize;
    let frame = (top - core::mem::size_of::<Frame>()) as *mut Frame;
    unsafe {
        // The stub restores FPU/SSE state from just below the frame, so give
        // the new task a clean one: all registers empty (the stack was
        // another task's before), default x87 control word and MXCSR.
        let fx = (frame as usize - FX_AREA) as *mut u8;
        clean_registers(fx);
        let mut f = template;
        if process.is_none() {
            f.rsp = (top - 8) as u64; // kernel threads run on this same stack
        }
        frame.write(f);
    }

    let mut guard = SCHED.lock();
    let s = guard.as_mut().expect("scheduler not initialised");
    let id = s.next_id;
    s.next_id += 1;
    if let Some(process) = process.as_ref().filter(|_| job == Job::Own) {
        process.job.store(id, Ordering::Relaxed);
    }
    // (The rest of its job may have been stopped just now, on another CPU.)
    let job = process.as_ref().map_or(0, |p| p.job.load(Ordering::Relaxed));
    let stopped = s.tasks.iter().find(|t| job != 0 && t.job() == job && t.state != State::Dead).map_or(Stopped::No, |t| t.stopped);
    // A thread is like the others of its process; a program as unimportant
    // as the one that starts it, but not as important; and the kernel's own
    // work comes before programs, but for what can wait.
    let like = s.tasks.iter().find(|t| pid != 0 && t.pid == pid).map(|t| t.nice);
    let nice = like.unwrap_or_else(|| match name {
        "memory" | "crashes" if process.is_none() => 15,
        _ if process.is_none() => -10,
        _ => s.current().nice.max(0),
    });
    // It comes after the one that starts it, which mostly has more to do
    // first (the rest of a pipeline).
    let (now, count) = (crate::timer::now_us(), s.weight_of_current());
    let by = s.current();
    let vtime = if by.idle { 0 } else { by.vtime + now.saturating_sub(by.since) * 1024 / count };
    let vtime = vtime.clamp(s.vmin, s.vmin + LEAD_US);
    s.tasks.push(Task {
        id,
        pid: if pid == 0 { id } else { pid },
        name: String::from(name),
        state: State::Ready,
        frame: frame as usize,
        wake_at: 0,
        waiting: None,
        polls: Vec::new(),
        signals: 0,
        stopped,
        in_handler: None,
        retrying: false,
        deadline: 0,
        fine_at: u64::MAX,
        fine_cpu: 0,
        since: 0,
        cpu_us: 0,
        vtime,
        nice,
        started: arch::ticks(),
        process,
        stack_place,
        on_cpu: None,
        idle: false,
        kstack_top: top as u64,
        _kstack: Some(stack),
    });
    s.nudge(1);
    id
}

/// Are there about as many tasks as there can be? (Asked before a program
/// starts another: some places are kept for the kernel.)
pub fn full() -> bool {
    SCHED.lock().as_ref().map_or(0, |s| s.tasks.len()) + 64 > memory::KERNEL_STACKS
}

/// Start a kernel thread.
pub fn spawn(name: &str, entry: fn()) -> u32 {
    let frame = Frame {
        rdi: entry as usize as u64,
        rip: task_entry as *const () as u64,
        cs: KERNEL_CS,
        rflags: 0x202, // interrupts enabled
        ss: KERNEL_DS,
        ..Frame::default()
    };
    create(name, 0, None, None, frame, Job::Same)
}

fn user_frame(entry: u64, stack: u64, arg1: u64, arg2: u64) -> Frame {
    Frame {
        rcx: arg1, // first two arguments in the Microsoft x64 calling convention
        rdx: arg2,
        rip: entry,
        cs: USER_CS,
        rflags: 0x202,
        rsp: stack,
        ss: USER_DS,
        ..Frame::default()
    }
}

/// Start a new process in the address space `space`, which it now owns.
/// `arg` arrives as the entry point's first argument. Returns the process ID.
#[allow(clippy::too_many_arguments)]
pub fn spawn_process(
    name: &str,
    command: &str,
    space: u64,
    entry: u64,
    stack: u64,
    layout: crate::exec::Layout,
    arg: u64,
    fds: FdTable,
    cwd: String,
    env: Vec<(String, String)>,
    trusted: bool,
) -> u32 {
    let starter = who();
    let (job, leads) = current_process().map_or((0, false), |p| (p.job.load(Ordering::Relaxed), p.leads.load(Ordering::Relaxed)));
    let who = if trusted { (0, 0) } else { starter }; // (else as whoever starts it)
    let process = Arc::new(Process {
        space,
        layout,
        brk: IrqLock::new(layout.heap),
        fds: IrqLock::new(fds),
        shared: IrqLock::new(Vec::new()),
        shm_next: AtomicU64::new(layout.shared),
        cwd: IrqLock::new(cwd),
        env: IrqLock::new(env),
        signal_handler: AtomicU64::new(0),
        signals_wanted: AtomicU32::new(0),
        job: AtomicU32::new(if leads { 0 } else { job }), // (0: see create)
        leads: AtomicBool::new(false),
        last_error: IrqLock::new(""),
        last_path: IrqLock::new(String::new()),
        threads: IrqLock::new(ThreadStacks { used: [false; MAX_THREADS], top_page: Vec::new() }),
        views: IrqLock::new(Vec::new()),
        changed_by: IrqLock::new(String::new()),
        file: String::from(name),
        command: String::from(command),
        user: AtomicU32::new(who.0),
        origin: AtomicU32::new(starter.0),
        group: AtomicU32::new(who.1),
    });
    let job = if leads { Job::Own } else { Job::Same };
    create(name, 0, Some(process), None, user_frame(entry, stack, arg, 0), job)
}

/// Start another thread in the calling process, running `entry(arg1, arg2)`
/// on a fresh stack. Returns the new thread's ID.
pub fn spawn_thread(entry: u64, arg1: u64, arg2: u64) -> Option<u32> {
    if full() {
        return None;
    }
    let (process, pid) = {
        let mut guard = SCHED.lock();
        let t = guard.as_mut()?.current();
        (t.process.clone()?, t.pid)
    };
    spawn_thread_in(process, pid, entry, arg1, arg2)
}

/// The same in another process, whose ID is `pid`.
pub fn spawn_thread_in(process: Arc<Process>, pid: u32, entry: u64, arg1: u64, arg2: u64) -> Option<u32> {
    if full() {
        return None;
    }
    if process.threads.lock().used.iter().all(|used| *used) {
        reap(); // (finished threads keep theirs until this)
    }
    // A stack no living thread has, the lowest number first. A
    // place used before still has its pages.
    let (place, known) = {
        let mut stacks = process.threads.lock();
        let place = stacks.used.iter().position(|used| !used)?;
        stacks.used[place] = true;
        (place, stacks.top_page.get(place).copied().unwrap_or(0))
    };
    let top = process.layout.threads_top - place as u64 * THREAD_STACK_SPACING;
    let mut top_page = known;
    if known == 0 {
        // (Out of memory half way: the place stays taken.)
        if !memory::promise_user(process.space, top - THREAD_STACK_PAGES * PAGE, top, false) {
            return None;
        }
        top_page = memory::map_user_page(process.space, top - PAGE, true)?;
        let mut stacks = process.threads.lock();
        if stacks.top_page.len() <= place {
            stacks.top_page.resize(place + 1, 0);
        }
        stacks.top_page[place] = top_page;
    }
    // Enter like a called function. The arguments go in registers for code
    // built with clang and also on the stack for code built with c-comp,
    // which passes everything there.
    let stack = top - 64 - 8;
    unsafe {
        ((top_page + PAGE - 72) as *mut u64).write(process.layout.gate() + THREAD_RETURN);
        ((top_page + PAGE - 64) as *mut u64).write(arg1);
        ((top_page + PAGE - 56) as *mut u64).write(arg2);
    }
    let name = process.file.clone();
    let id = create(&name, pid, Some(process), Some(place), user_frame(entry, stack, arg1, arg2), Job::Same);
    // (Another program's may have ended meanwhile: then so does this.)
    let mut guard = SCHED.lock();
    let s = guard.as_mut()?;
    if !s.tasks.iter().any(|t| t.pid == pid && t.id != id && t.state != State::Dead) {
        s.kill_process(pid);
        return None;
    }
    Some(id)
}

/// Called from the interrupt dispatcher. Saves the interrupted task's frame
/// and returns the frame of the task this CPU should run next.
///
/// On return the scheduler lock is STILL HELD: the caller is still standing
/// on the old task's stack. `finish_switch` releases it once that is no
/// longer true.
pub fn schedule(frame: *mut Frame, why: Why) -> *mut Frame {
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else {
        crate::timer::arm(false, u64::MAX);
        return frame;
    };
    let cpu = arch::cpu_id();
    KICKED[cpu].store(false, Ordering::Relaxed);
    let now = arch::ticks();
    let now_us = crate::timer::now_us();
    let cur = s.index_of(s.current[cpu]).expect("current task vanished");
    let weight = s.weight(&s.tasks[cur]);

    {
        let t = &mut s.tasks[cur];
        t.frame = frame as usize;
        let ran = now_us.saturating_sub(t.since);
        t.cpu_us += ran;
        t.since = now_us;
        t.vtime += (ran * 1024).div_ceil(weight);
        t.fine_cpu = cpu;
        if t.state == State::Running {
            t.state = State::Ready;
        }
        t.on_cpu = None;
    }
    // A finished task has now left its CPU, so its memory can be reclaimed:
    // tell whoever is waiting for exactly that (see the wait system call).
    if s.tasks[cur].state == State::Dead {
        s.wake(Wait::Exit);
    }
    let mut wake = u64::MAX;
    let mut woke = 0;
    let vmin = s.vmin;
    for t in s.tasks.iter_mut().filter(|t| matches!(t.state, State::Sleeping | State::Blocked)) {
        if now >= t.wake_at || now_us >= t.fine_at {
            t.ready(vmin);
            woke += 1;
        } else if t.fine_cpu == cpu {
            wake = wake.min(t.fine_at);
        }
    }

    // The ready task that has had the least and that no CPU is running (of
    // equals the first after the current one). Failing that, this CPU's
    // idle task.
    let n = s.tasks.len();
    let mut next: Option<usize> = None;
    let mut least = u64::MAX;
    for i in (1..=n).map(|i| (cur + i) % n) {
        let t = &s.tasks[i];
        if t.idle || t.stopped != Stopped::No || !matches!(t.state, State::Ready | State::Running) {
            continue;
        }
        least = least.min(t.vtime);
        if t.can_run() && (i != cur || why != Why::Yield || next.is_none()) && next.map_or(true, |best| t.vtime < s.tasks[best].vtime) {
            next = Some(i);
        }
    }
    if least != u64::MAX {
        s.vmin = s.vmin.max(least);
    }
    let next = next.unwrap_or_else(|| s.index_of(s.idle[cpu]).expect("idle task vanished"));

    let t = &mut s.tasks[next];
    t.state = State::Running;
    t.on_cpu = Some(cpu);
    t.fine_at = u64::MAX;
    t.since = now_us;
    let idle = t.idle;
    if t.kstack_top != 0 {
        arch::set_kernel_stack(t.kstack_top);
    }
    memory::switch_address_space(t.process.as_ref().map_or(memory::kernel_address_space(), |p| p.space));
    let next_frame = t.frame as *mut Frame;
    s.current[cpu] = t.id;
    // Others that could run now: idle CPUs do not look by themselves.
    let waiting = s.tasks.iter().filter(|t| t.can_run()).count();
    if waiting > 0 && woke > 0 {
        s.nudge(waiting);
    } else {
        s.kick_idle(waiting);
    }
    crate::timer::arm(idle, wake);

    core::mem::forget(guard);
    UNLOCK_PENDING[cpu].store(true, Ordering::Relaxed);
    next_frame
}

/// Called by the interrupt exit path once the CPU is on the stack of the
/// task it is resuming. Releases the lock `schedule` kept.
pub fn finish_switch() {
    if UNLOCK_PENDING[arch::cpu_id()].swap(false, Ordering::Relaxed) {
        unsafe { SCHED.force_unlock() };
    }
}

/// How much a process matters, -20 (most) to 19, and to change that. None:
/// there is no such process.
pub fn nice(pid: u32, set: Option<i8>) -> Option<i8> {
    let mut guard = SCHED.lock();
    let s = guard.as_mut()?;
    let most = s.vmin + LEAD_US;
    let mut found = None;
    for t in s.tasks.iter_mut().filter(|t| t.pid == pid && !t.idle && t.state != State::Dead) {
        if let Some(nice) = set {
            t.nice = nice.clamp(-20, 19);
            t.vtime = t.vtime.min(most); // (no old debts)
        }
        found = Some(t.nice);
    }
    found
}

/// The user looks at this process's window now.
pub fn set_front(pid: u32) {
    if let Some(s) = SCHED.lock().as_mut() {
        s.front = pid;
    }
}

pub fn yield_now() {
    unsafe { asm!("int 0x81") };
}

/// Mark the running task as asleep until `until` (microseconds since boot).
/// It keeps running until the next call to `schedule`, so follow this with a
/// yield.
pub fn sleep_current(until: u64) -> bool {
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else { return false };
    let t = s.current();
    if t.idle {
        return false; // idle tasks must always stay runnable
    }
    // The task may have been killed from another core while it was on its way
    // here (its own `retry!` loop, say). Never bring a dead task back to life:
    // leave it dead so the scheduler never runs it again.
    if t.state == State::Dead {
        return false;
    }
    t.wake_at = u64::MAX;
    t.fine_at = until;
    t.state = State::Sleeping;
    true
}

/// How many wake-ups there have been so far. Read this *before* checking
/// whether there is anything to wait for, and hand it to `block_current`.
pub fn events() -> u64 {
    EVENTS.load(Ordering::SeqCst)
}

/// Mark the running task as blocked until `wake(on)` is called. Does nothing
/// (returns false) if a wake-up has happened since the caller read `seen`
/// from `events`: the thing it is waiting for may already be there. Like
/// `sleep_current`, the task keeps running until the next `schedule`.
pub fn block_current(on: Wait, seen: u64) -> bool {
    block_until(on, seen, arch::ticks() + BLOCK_RECHECK_TICKS)
}

/// Like `block_current`, but look again at tick `until` at the latest.
pub fn block_until(on: Wait, seen: u64, until: u64) -> bool {
    block_until_us(on, seen, until, u64::MAX)
}

/// The same, and at the moment `fine` (microseconds since boot).
pub fn block_until_us(on: Wait, seen: u64, until: u64, fine: u64) -> bool {
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else { return false };
    let t = s.current();
    if t.idle || t.state == State::Dead {
        return false;
    }
    // (A call that waits for the disk starts anew when a signal comes in
    // between: the program need not know.)
    t.retrying = on != Wait::Disk;
    // A signal is waiting: go back to user mode so its handler can run.
    if t.signals != 0 && t.in_handler.is_none() {
        return false;
    }
    if EVENTS.load(Ordering::SeqCst) != seen {
        return false;
    }
    t.wake_at = until.max(arch::ticks() + 1);
    t.fine_at = fine;
    t.waiting = Some(on);
    t.state = State::Blocked;
    true
}

/// A system call is starting: whatever the task's previous one was doing,
/// it is no longer waiting to be run again. Returns true if this is that
/// same call being run again (rather than a new one).
pub fn syscall_started() -> bool {
    let mut guard = SCHED.lock();
    guard.as_mut().map_or(false, |s| core::mem::replace(&mut s.current().retrying, false))
}

/// The time limit of the calling task's current system call, in
/// microseconds since boot.
pub fn call_deadline() -> u64 {
    let mut guard = SCHED.lock();
    guard.as_mut().map_or(0, |s| s.current().deadline)
}

pub fn set_call_deadline(at: u64) {
    let mut guard = SCHED.lock();
    if let Some(s) = guard.as_mut() {
        s.current().deadline = at;
    }
}

/// What a waiting system call returns when a signal handler ran instead of
/// the thing it was waiting for ("interrupted").
pub const EINTR: i64 = -4;

/// Block the calling kernel thread until `wake(on)` (or a wake-up that
/// raced with the caller's check, in which case it returns at once).
pub fn wait_for(on: Wait, seen: u64) {
    if block_current(on, seen) {
        yield_now();
    }
}

/// Make every task blocked on `on` runnable. Safe from interrupt handlers.
pub fn wake(on: Wait) {
    let mut guard = SCHED.lock();
    match guard.as_mut() {
        Some(s) => s.wake(on),
        None => {
            EVENTS.fetch_add(1, Ordering::SeqCst);
        }
    }
}

/// A number in memory was changed: wake up to `most` that wait for that.
pub fn wake_word(address: u64, most: usize) -> usize {
    let mut guard = SCHED.lock();
    EVENTS.fetch_add(1, Ordering::SeqCst);
    guard.as_mut().map_or(0, |s| s.wake_some(Wait::Word(address), most))
}

/// Block until one of several things happens (see `block_until_us`).
pub fn block_poll(on: Vec<Wait>, seen: u64, until: u64, fine: u64) -> bool {
    let old = {
        let mut guard = SCHED.lock();
        let Some(s) = guard.as_mut() else { return false };
        core::mem::replace(&mut s.current().polls, on)
    };
    drop(old);
    block_until_us(Wait::Poll, seen, until, fine)
}

/// Is any thread of this process still running?
pub fn alive(pid: u32) -> bool {
    let guard = SCHED.lock();
    guard.as_ref().map_or(false, |s| s.tasks.iter().any(|t| t.pid == pid && t.state != State::Dead))
}

pub fn ms_to_ticks(ms: u64) -> u64 {
    (ms.saturating_mul(TICK_HZ).saturating_add(999)) / 1000
}

pub fn sleep_ms(ms: u64) {
    if sleep_current(crate::timer::now_us().saturating_add(ms.saturating_mul(1000))) {
        yield_now();
    }
}

/// End the calling task's whole process (all its threads) and remember the
/// exit code. The caller keeps running until the next call to `schedule`.
///
/// Returns the process, so the caller can close its files and pipes straight
/// away (others may be waiting on them) without holding the scheduler lock.
pub fn exit_current(code: i64) -> Option<Arc<Process>> {
    let mut guard = SCHED.lock();
    let s = guard.as_mut()?;
    let t = s.current();
    if t.idle {
        return None;
    }
    let pid = t.pid;
    let process = t.process.clone();
    s.kill_process(pid);
    record_exit(pid, code);
    process
}

/// End just the calling thread. If it was the process's last one, the
/// process is over (exit code 0) and is returned, as from `exit_current`.
pub fn exit_thread() -> Option<Arc<Process>> {
    let mut guard = SCHED.lock();
    let s = guard.as_mut()?;
    let t = s.current();
    if t.idle {
        return None;
    }
    t.state = State::Dead;
    let pid = t.pid;
    let process = t.process.clone();
    s.wake(Wait::Exit);
    if s.tasks.iter().any(|t| t.pid == pid && t.state != State::Dead) {
        return None; // other threads carry on
    }
    record_exit(pid, 0);
    process
}

/// End the calling kernel thread.
pub fn exit() -> ! {
    let _ = exit_thread();
    loop {
        yield_now();
    }
}

/// Thread ID of the calling task.
pub fn current_id() -> u32 {
    let mut guard = SCHED.lock();
    guard.as_mut().map_or(0, |s| s.current().id)
}

/// Process ID of the calling task.
pub fn current_pid() -> u32 {
    let mut guard = SCHED.lock();
    guard.as_mut().map_or(0, |s| s.current().pid)
}

/// True if the caller is one of the per-CPU idle tasks (or early boot code).
pub fn current_is_idle() -> bool {
    let mut guard = SCHED.lock();
    guard.as_mut().map_or(true, |s| s.current().idle)
}

/// The process the calling task belongs to, if it is a user task.
/// Is a program's thread running here (rather than one of the kernel's)?
pub fn is_user() -> bool {
    SCHED.lock().as_mut().is_some_and(|s| s.current().process.is_some())
}

pub fn current_process() -> Option<Arc<Process>> {
    let mut guard = SCHED.lock();
    guard.as_mut()?.current().process.clone()
}

/// A process by its ID (None for the kernel's own tasks).
pub fn process(pid: u32) -> Option<Arc<Process>> {
    let guard = SCHED.lock();
    guard.as_ref()?.tasks.iter().find(|t| t.pid == pid && t.state != State::Dead)?.process.clone()
}

/// Kill whatever was running when an exception hit: the whole process for a
/// user task, just the thread for a kernel one. Returns its process ID and
/// the frame to resume instead, or None if an idle task (the kernel proper)
/// was at fault.
/// (The name comes back as copied bytes: a crash may have happened while the
/// heap was locked, so nothing is allocated here.)
pub fn kill_current(frame: *mut Frame) -> Option<(u32, [u8; 32], *mut Frame)> {
    let mut name = [0u8; 32];
    let in_user_mode;
    let pid = {
        let mut guard = SCHED.lock();
        let s = guard.as_mut()?;
        let t = s.current();
        if t.idle {
            return None;
        }
        let pid = t.pid;
        in_user_mode = t.process.is_some() && unsafe { (*frame).cs } & 3 == 3;
        for (to, from) in name.iter_mut().zip(t.name.bytes().filter(|b| b.is_ascii_graphic())) {
            *to = from;
        }
        if t.process.is_some() {
            s.kill_process(pid);
        } else {
            t.state = State::Dead;
            s.wake(Wait::Exit);
        }
        pid
    };
    if in_user_mode {
        record_exit(pid, crate::crash::EXIT_CODE); // (a fault in the kernel may have been in the heap: no code then)
    }
    Some((pid, name, schedule(frame, Why::Yield)))
}

/// Kill a process (all its threads). Safe from interrupt context: a victim
/// that is running right now is simply never scheduled again.
fn kill_pid(pid: u32) -> Option<bool> {
    let mut guard = SCHED.lock();
    let s = guard.as_mut()?;
    let own_pid = s.current().pid;
    (s.kill_process(pid) > 0).then_some(pid == own_pid)
}

pub fn kill(pid: u32) -> Result<(), &'static str> {
    match kill_pid(pid) {
        None => Err("no such process (or it is an idle task, which cannot be killed)"),
        Some(true) => loop {
            yield_now();
        },
        Some(false) => Ok(()),
    }
}

/// Whom the program that is running works for: user and group.
pub fn who() -> (u32, u32) {
    current_process().map_or((0, 0), |p| (p.user.load(Ordering::Relaxed), p.group.load(Ordering::Relaxed)))
}

/// May the running program end another one, or look into it? (Its own user's,
/// and the system may do everything.)
pub fn may_touch(other: &Process) -> bool {
    let me = who().0;
    me == 0 || me == other.user.load(Ordering::Relaxed)
}

/// Those of these programs that Ctrl+C at the caller's terminal may end: its
/// user's, and what its user started that runs as the system (sudo).
pub fn own_only(pids: &mut Vec<u32>) {
    let me = who().0;
    if me != 0 {
        pids.retain(|&pid| process(pid).is_some_and(|p| may_touch(&p) || p.origin.load(Ordering::Relaxed) == me));
    }
}

/// The programs of a user, also those of the system that it started (but not
/// the caller).
pub fn programs_of(user: u32) -> Vec<u32> {
    let me = current_pid();
    let guard = SCHED.lock();
    let mut pids: Vec<u32> = guard.as_ref().map_or(Vec::new(), |s| {
        s.tasks.iter().filter(|t| t.pid != me && t.state != State::Dead && t.process.as_ref().is_some_and(|p| p.user.load(Ordering::Relaxed) == user || p.origin.load(Ordering::Relaxed) == user)).map(|t| t.pid).collect()
    });
    pids.sort_unstable();
    pids.dedup();
    pids
}

fn is_kernel_part(pid: u32) -> bool {
    let guard = SCHED.lock();
    guard.as_ref().map_or(false, |s| s.tasks.iter().any(|t| t.pid == pid && t.process.is_none() && t.name != "worker"))
}

/// Is any thread of this process still alive?
pub fn is_alive(pid: u32) -> bool {
    let guard = SCHED.lock();
    guard.as_ref().map_or(false, |s| s.tasks.iter().any(|t| t.pid == pid && t.state != State::Dead))
}

/// Does any trace of this process remain: a live thread, or a dead one
/// whose memory has not been reclaimed yet?
pub fn exists(pid: u32) -> bool {
    let guard = SCHED.lock();
    guard.as_ref().map_or(false, |s| s.tasks.iter().any(|t| t.pid == pid))
}

/// Is this thread alive, and part of the caller's process?
pub fn thread_alive(tid: u32) -> bool {
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else { return false };
    let pid = s.current().pid;
    s.tasks.iter().any(|t| t.id == tid && t.pid == pid && t.state != State::Dead)
}

impl Foreground {
    pub const fn new() -> Foreground {
        Foreground { pids: Vec::new(), jobs: Vec::new(), lead: 0 }
    }

    /// The caller says which processes Ctrl+C should go to (none: it is only
    /// a key). When a shell with jobs says so, those are the jobs that have
    /// the terminal from now on.
    pub fn set(&mut self, pids: &[u32]) {
        self.pids.clear();
        self.pids.extend_from_slice(pids);
        let mut guard = SCHED.lock();
        let Some(s) = guard.as_mut() else { return };
        let me = s.current();
        let (lead, own) = (me.pid, me.job());
        if !me.process.as_ref().is_some_and(|p| p.leads.load(Ordering::Relaxed)) {
            return;
        }
        self.lead = lead;
        self.jobs.clear();
        for t in s.tasks.iter().filter(|t| t.pid != lead && pids.contains(&t.pid)) {
            let job = t.job();
            if job != 0 && job != own && !self.jobs.contains(&job) {
                self.jobs.push(job);
            }
        }
        let jobs = &self.jobs;
        s.go_on(|t| t.stopped == Stopped::WantsInput && jobs.contains(&t.job()));
    }

    /// Ctrl+Z: stop the jobs that have the terminal. False if there are
    /// none, or if the program there wants that key for itself.
    pub fn stop(&self) -> bool {
        let mut guard = SCHED.lock();
        let Some(s) = guard.as_mut() else { return false };
        let own = s.tasks.iter().any(|t| self.pids.contains(&t.pid) && t.process.as_ref().is_some_and(|p| p.wants(SIGTSTP)));
        !own && !self.jobs.is_empty() && s.stop(Stopped::Told, |t| self.jobs.contains(&t.job())) > 0
    }

    /// The caller wants to read from this terminal. If another job of the
    /// same shell has it now, the caller's is stopped until its turn comes
    /// (true): what is typed is not for it.
    pub fn not_yet(&self) -> bool {
        let mut guard = SCHED.lock();
        let Some(s) = guard.as_mut() else { return false };
        let me = s.current();
        let job = me.job();
        if self.lead == 0 || job == 0 || self.jobs.contains(&job) || me.process.as_ref().is_some_and(|p| p.leads.load(Ordering::Relaxed)) {
            return false;
        }
        let Some(lead) = s.tasks.iter().find(|t| t.pid == self.lead && t.state != State::Dead) else { return false };
        if lead.job() == job {
            return false; // (it started that shell)
        }
        s.stop(Stopped::WantsInput, |t| t.job() == job);
        true
    }
}

/// Say who has the keyboard.
pub fn set_foreground(pids: &[u32]) {
    FOREGROUND.lock().set(pids);
}

pub fn foreground() -> Foreground {
    FOREGROUND.lock().clone()
}

/// Is this process there, but stopped?
pub fn is_stopped(pid: u32) -> bool {
    SCHED.lock().as_ref().map_or(false, |s| s.is_stopped(pid))
}

/// The caller's programs are jobs of their own from now on (or no longer).
pub fn lead_jobs(on: bool) {
    if let Some(process) = current_process() {
        process.leads.store(on, Ordering::Relaxed);
    }
}

/// The caller is not part of what the shell that started it stops.
pub fn leave_job() {
    if let Some(process) = current_process() {
        process.job.store(0, Ordering::Relaxed);
    }
}

/// Stop the job of the caller. False if it is in none.
pub fn stop_own_job() -> bool {
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else { return false };
    let job = s.current().job();
    job != 0 && s.stop(Stopped::Told, |t| t.job() == job) > 0
}

/// Stop a whole job, let it go on, or send another signal to all of it.
pub fn signal_job(job: u32, signal: u32) -> Result<(), &'static str> {
    if job == 0 || !(1..32).contains(&signal) {
        return Err("no such signal");
    }
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else { return Err("no such job") };
    let (me, all) = {
        let by = s.current().process.as_ref().map_or(0, |p| p.user.load(Ordering::Relaxed));
        (by, by == 0)
    };
    let mine = |t: &Task| {
        t.job() == job && (all || t.process.as_ref().is_some_and(|p| p.user.load(Ordering::Relaxed) == me || p.origin.load(Ordering::Relaxed) == me))
    };
    let some = match signal {
        SIGCONT => s.go_on(mine) > 0,
        SIGSTOP | SIGTSTP => s.stop(Stopped::Told, mine) > 0,
        _ => {
            let mut pids: Vec<u32> = s.tasks.iter().filter(|t| t.state != State::Dead && mine(t)).map(|t| t.pid).collect();
            pids.dedup();
            pids.iter().fold(false, |any, &pid| s.deliver(pid, signal) | any)
        }
    };
    if some { Ok(()) } else { Err("no such job") }
}

/// Ctrl+C from the keyboard or serial interrupt: every foreground process
/// gets an interrupt signal, which ends it unless it has a handler. Returns
/// true if there was a foreground process to signal.
pub fn interrupt_foreground() -> bool {
    let pids = FOREGROUND.lock().pids.clone();
    signal_pids(&pids, SIGINT)
}

/// Ctrl+Z from the keyboard. True if it stopped something.
pub fn stop_foreground() -> bool {
    foreground().stop()
}

/// Send a signal to each of these processes. Returns true if any of them
/// existed.
pub fn signal_pids(pids: &[u32], signal: u32) -> bool {
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else { return false };
    let mut signalled = false;
    for &pid in pids {
        signalled |= s.signal(pid, signal);
    }
    signalled
}

/// Send a signal to a user process. A kernel thread cannot run handlers, so
/// any signal simply ends it.
pub fn send_signal(pid: u32, signal: u32) -> Result<(), &'static str> {
    if !(1..32).contains(&signal) {
        return Err("no such signal");
    }
    if process(pid).is_some_and(|p| !may_touch(&p)) {
        return Err("that is somebody else's program");
    }
    let delivered = {
        let mut guard = SCHED.lock();
        guard.as_mut().map_or(false, |s| s.signal(pid, signal))
    };
    if !delivered {
        // Parts of the kernel (the disk, the network ...) are nobody's to end:
        // they would not come back. Only the ones made for trying things are.
        if is_kernel_part(pid) {
            return Err("that is a part of the kernel");
        }
        return kill(pid);
    }
    Ok(())
}

/// Install (or with 0, remove) the calling process's signal handler.
/// `wanted`: see `Process::signals_wanted`.
pub fn set_signal_handler(handler: u64, wanted: u32) {
    if let Some(process) = current_process() {
        process.signals_wanted.store(wanted, Ordering::Relaxed);
        process.signal_handler.store(handler, Ordering::Relaxed);
    }
}

/// Where a signal handler returns to: a page the loader maps into every
/// process (Layout::gate), holding the `sigreturn` system call.
/// Where in it a thread's first function returns to, if it does: the end of it.
pub const THREAD_RETURN: u64 = 16;

/// Called on the way back to user mode. If the task has a signal waiting
/// and is not already handling one, rearrange its saved registers so that
/// it resumes inside its handler instead; `signal_return` undoes this.
pub fn deliver_signals(frame: *mut Frame) {
    if SIGNALS_PENDING.load(Ordering::Relaxed) == 0 {
        return;
    }
    let f = unsafe { &mut *frame };
    let mut guard = SCHED.lock();
    let Some(s) = guard.as_mut() else { return };
    let t = s.current();
    if t.signals == 0 || t.in_handler.is_some() || t.state == State::Dead {
        return;
    }
    let Some(process) = t.process.clone() else { return };
    let signal = t.signals.trailing_zeros();
    t.signals &= !(1 << signal);
    SIGNALS_PENDING.fetch_sub(1, Ordering::SeqCst);
    let pid = t.pid;

    // The handler is entered like a called function: return address on the
    // stack, the signal number in rcx and (for c-comp code, which takes its
    // arguments from the stack) in the slot above the return address.
    let handler = process.signal_handler.load(Ordering::Relaxed);
    let stack = (f.rsp.wrapping_sub(256) & !0xF).wrapping_sub(8);
    if handler == 0 || !memory::user_range_ok(process.space, stack, 48, true) {
        s.kill_process(pid);
        return;
    }
    let fx_area = ((frame as usize - FX_AREA) & !0xF) as *mut u8;
    let mut saved = Box::new(SavedContext { frame: *f, fx: [0; FX_AREA] });
    // If the handler is interrupting a system call that was waiting (its
    // `int 0x80` is set to run again), that call does not go back to
    // waiting afterwards: it returns EINTR, so the program gets a chance to
    // act on whatever its handler did.
    let t = s.current();
    if t.retrying {
        t.retrying = false;
        saved.frame.rip += 2;
        saved.frame.rax = EINTR as u64;
    }
    unsafe {
        core::ptr::copy_nonoverlapping(fx_area, saved.fx.as_mut_ptr(), FX_AREA);
        clean_registers(fx_area); // (the handler starts like a program)
    }
    memory::copy_to(process.space, stack, &process.layout.gate().to_le_bytes());
    memory::copy_to(process.space, stack + 8, &(signal as u64).to_le_bytes());
    s.current().in_handler = Some(saved);
    f.rip = handler;
    f.rsp = stack;
    f.rcx = signal as u64;
    f.rflags = 0x202;
}

/// The `sigreturn` system call: a signal handler has finished, so put back
/// the state it interrupted. Returns false if no handler was running.
pub fn signal_return(frame: *mut Frame) -> bool {
    let saved = {
        let mut guard = SCHED.lock();
        guard.as_mut().and_then(|s| s.current().in_handler.take())
    };
    let Some(saved) = saved else { return false };
    let fx_area = ((frame as usize - FX_AREA) & !0xF) as *mut u8;
    unsafe {
        *frame = saved.frame;
        core::ptr::copy_nonoverlapping(saved.fx.as_ptr(), fx_area, FX_AREA);
    }
    true
}

/// Exit code of process `pid`, if it called exit (rather than being killed)
/// recently enough to still be on record.
pub fn exit_code(pid: u32) -> Option<i64> {
    EXIT_CODES.lock().iter().rev().find(|(p, _)| *p == pid).map(|&(_, code)| code)
}

/// Free the stacks (and, with a process's last thread, the address space)
/// of dead tasks that no CPU is still standing on. Called from idle tasks.
pub fn reap() {
    // Collect the dead under the lock, but let them go after releasing it:
    // dropping a process closes files and frees memory, which is slow and
    // takes other locks.
    let mut dead = Vec::new();
    {
        let mut guard = SCHED.lock();
        if let Some(s) = guard.as_mut() {
            let mut i = 0;
            while i < s.tasks.len() {
                if s.tasks[i].state == State::Dead && s.tasks[i].on_cpu.is_none() {
                    let lost = s.tasks[i].signals.count_ones();
                    if lost > 0 {
                        SIGNALS_PENDING.fetch_sub(lost, Ordering::SeqCst);
                    }
                    dead.push(s.tasks.remove(i));
                } else {
                    i += 1;
                }
            }
        }
    }
    for task in &dead {
        if let (Some(process), Some(place)) = (&task.process, task.stack_place) {
            process.threads.lock().used[place] = false;
        }
    }
    // Programs may have each other's memory (procmem.rs): one that has ended
    // lets go of the others', or two of them would keep each other forever.
    let gone: Vec<Arc<Process>> = dead.iter().filter_map(|t| if exists(t.pid) { None } else { t.process.clone() }).collect();
    drop(dead);
    for process in gone {
        // (Its files and pipes too: another may keep its memory for long.)
        let views = core::mem::take(&mut *process.views.lock());
        let fds = core::mem::take(&mut *process.fds.lock());
        let shared = core::mem::take(&mut *process.shared.lock());
        drop((views, fds, shared));
    }
    let now = arch::ticks();
    let old: Vec<(u64, Arc<Process>)> = LET_GO.lock().extract_if(.., |(when, _)| *when < now).collect();
    drop(old);
}

/// Processes to be let go of once no processor can remember their pages.
static LET_GO: IrqLock<Vec<(u64, Arc<Process>)>> = IrqLock::new(Vec::new());

pub fn let_go_later(process: Arc<Process>) {
    LET_GO.lock().push((arch::ticks() + 5, process));
}

/// Interrupt the other processors: they forget the page tables' entries
/// (see arch::interrupt_dispatch) and choose anew what to run.
pub fn interrupt_others() {
    let me = arch::cpu_id();
    for cpu in 0..CPUS.load(Ordering::Relaxed) as usize {
        if cpu != me {
            crate::timer::send_ipi(APIC_IDS[cpu].load(Ordering::Relaxed), crate::timer::VEC_RESCHEDULE as u32);
        }
    }
}

pub struct TaskInfo {
    pub id: u32,
    pub pid: u32,
    pub name: String,
    pub state: State,
    pub stopped: bool,
    pub cpu_us: u64,
    pub user: bool,
    pub cpu: Option<usize>,
    /// Ticks since boot at which it was started.
    pub started: u64,
    /// What it waits for, if it is blocked.
    pub waiting: Option<Wait>,
}

pub fn list() -> Vec<TaskInfo> {
    let guard = SCHED.lock();
    guard.as_ref().map_or(Vec::new(), |s| {
        s.tasks
            .iter()
            .map(|t| TaskInfo {
                id: t.id,
                pid: t.pid,
                name: t.name.clone(),
                state: t.state,
                stopped: t.stopped != Stopped::No,
                cpu_us: t.cpu_us + if t.on_cpu.is_some() { crate::timer::now_us().saturating_sub(t.since) } else { 0 },
                user: t.process.is_some(),
                cpu: t.on_cpu,
                started: t.started,
                waiting: if t.state == State::Blocked { t.waiting } else { None },
            })
            .collect()
    })
}
