#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only OR MIT
"""Opt-in CPU-only G16 submission, publication and deferred TLBI microbenchmark.

Each pair replays the same fixed-seed virtual flights with contiguous and sparse
16 KiB pages. One decision is one Engine::pick attempt, including empty picks
while waiting. Time includes the synthetic transport, retirement and unmap
loop, excluding fixture setup and compilation. Ring writes count producer
stores, TLBI ops count calls at the memory helper boundary. Peak backing counts
modelled shared pool bytes only. No GPU, firmware, driver or device is opened.
"""
import argparse
import os
from pathlib import Path
import shlex
import subprocess
import tempfile

ASAHI = Path(__file__).resolve().parents[2] / 'drivers/gpu/drm/asahi'


def item(source, signature):
    start = source.index(signature)
    end = source.index('{', start) + 1
    depth = 1
    while depth:
        depth += (source[end] == '{') - (source[end] == '}')
        end += 1
    return source[start:end]


def extract():
    def read(path):
        return (ASAHI / (path + '.rs')).read_text()

    def methods(source, *names):
        return '\n'.join('pub(crate) ' + item(source, 'fn ' + name + '(') for name in names)

    def constant(source, name):
        return next(line.strip() for line in source.splitlines() if f'const {name}:' in line)

    cmd, job, queue, engine, hw = (read('g16/' + name) for name in
                                   ('command', 'job', 'queue', 'engine', 'hw'))
    mmu, mem = read('mmu'), read('mem')
    parts = {
        'ORDER': cmd[cmd.index('/// Exact queue-local command ordinal'):
                     cmd.index('/// A validated render command.')],
        'QUEUE': methods(queue, 'check', 'cancelled_through'),
        'JOB': methods(job, 'render_dependencies_retired', 'check_command_dependencies',
                       'command_published', 'command_retired', 'can_fold_horizon_cmd'),
        'PROGRESS': item(engine, 'pub(crate) struct Progress {') + item(engine, 'impl Progress {'),
        'AGE': constant(engine, 'AGE_TURNS'),
        'PICK': methods(engine, 'rank', 'pick'),
        'POST': methods(engine, 'publish_producer'),
        'RING': methods(engine, 'flush_doorbells'),
        'PIPES': constant(hw, 'COMPUTE_PIPES'),
        'SEEDS': constant(hw, 'T6031_COMPUTE_SEEDS'),
        'CAP': constant(hw, 'QUEUE_CAP'),
        'GLOBAL': constant(mem, 'UAT_UPPER_HALF') + item(mem, 'pub(crate) fn may_be_global('),
        'MERGE': constant(mmu, 'DEFERRED_TLBI_MAX_RANGES') + methods(mmu, 'merge_tlbi_ranges'),
        'FLUSH': methods(mmu, 'tlbi_range', 'flush_deferred_tlbi'),
    }
    source = HARNESS
    for name, code in parts.items():
        source = source.replace('__' + name + '__', code)
    return source


HARNESS = r'''
#![allow(dead_code)]
use std::{
    cell::Cell,
    collections::VecDeque,
    hint::black_box,
    sync::{
        atomic::{AtomicBool, AtomicU32, AtomicU64, Ordering},
        Arc,
    },
    time::Instant,
};
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct Error(i32);
impl Error {
    fn from_errno(n: i32) -> Self {
        Self(n)
    }
}
type Result<T = ()> = std::result::Result<T, Error>;
const EAGAIN: Error = Error(-11);
const EIO: Error = Error(-5);
const EINVAL: Error = Error(-22);
const EOVERFLOW: Error = Error(-75);
const ECANCELED: Error = Error(-125);
const SEED: u64 = 0x6031516c;
__PIPES__
__SEEDS__
__CAP__
mod command {
    use super::*;
    pub const RENDER: usize = 0;
    pub const COMPUTE: usize = 1;
    pub const NONE: u16 = u16::MAX;
    pub enum Command {
        Compute(()),
    }
    __ORDER__
}
use command::{Command, Order, COMPUTE, NONE, RENDER};
mod fence {
    pub fn check_dependencies(_: &()) -> super::Result {
        Ok(())
    }
}
mod object {
    pub struct FwObject(pub std::cell::Cell<u32>);
    impl FwObject {
        pub fn w32(&self, _: usize, h: u32) -> super::Result {
            self.0.set(h);
            Ok(())
        }
    }
}
#[derive(Default)]
struct QueueState {
    priority: u32,
    turn: AtomicU64,
    published: [AtomicU64; 2],
    completed: [AtomicU64; 2],
    cancelled_at: [AtomicU64; 2],
    compute_ooo: AtomicU64,
}
impl QueueState {
    __QUEUE__
}
struct Wait {
    queue: Arc<QueueState>,
    last_ordinal: [Option<u64>; 2],
}
impl Wait {
    fn is_failed(&self) -> bool {
        false
    }
}
struct Vm {
    id: usize,
    status: Cell<i32>,
}
__PROGRESS__
struct Job {
    queue: Arc<QueueState>,
    vm: Arc<Vm>,
    orders: Vec<Order>,
    commands: Vec<Command>,
    fw_waits: Vec<Wait>,
    inputs: (),
    terminal_retired: AtomicBool,
    progress: Progress,
}
struct Engine {
    turn: u64,
    pending: Vec<Arc<Job>>,
    long_compute_gap_ns: u64,
    session: Session,
}
#[derive(Clone, Copy)]
enum Channel {
    Ta,
    Fs,
    Compute,
}
struct Session(u64);
impl Session {
    fn ring(&mut self, _: Channel) -> Result {
        self.0 += 1;
        Ok(())
    }
}
mod submit {
    use super::*;
    mod qstate {
        pub const WRITE: usize = 0;
    }
    fn now_ns() -> u64 {
        0
    }
    fn sends_long_compute(_: &Job) -> bool {
        false
    }
    fn command(j: &Job, i: u32) -> Option<&Command> {
        j.commands.get(i as usize)
    }
    __AGE__
    __POST__
    impl Job {
        __JOB__
    }
    impl Engine {
        __PICK__
        __RING__
    }
    pub fn post(e: &mut Engine, ring: &object::FwObject, count: u32, stats: &mut Stats) {
        let head = (ring.0.get() + count) % QUEUE_CAP;
        publish_producer(ring, head, &mut stats.writes).unwrap();
        e.flush_doorbells(&mut (1u8 << Channel::Compute as u8)).unwrap();
        black_box(ring.0.get());
    }
}
type KVec<T> = Vec<T>;
const UAT_NUM_CTX: usize = 64;
__MERGE__
mod mem {
    use super::*;
    __GLOBAL__
    thread_local! {pub static OPS:Cell<u64>=const{Cell::new(0)};}
    pub fn sync() {
        std::sync::atomic::compiler_fence(Ordering::SeqCst);
    }
    pub fn tlbi_range(a: u8, v: usize, n: usize) {
        black_box((a, v, n));
        OPS.with(|ops| ops.set(ops.get() + 1));
    }
    pub use tlbi_range as tlbi_range_or_asid;
    pub fn tlbi_asid(a: u8) {
        tlbi_range(a, 0, 0);
    }
}
#[derive(PartialEq)]
enum UatFirmware {
    Handoff,
    PublishedRoots,
}
impl UatFirmware {
    fn is_no_peer(&self) -> bool {
        false
    }
}
struct Inner {
    firmware: UatFirmware,
    m4_adopted: bool,
}
impl Inner {
    fn lock(&self) -> &Self {
        self
    }
    fn contexts_naming_root(&self, root: u64, _: bool) -> u64 {
        1 << root
    }
}
struct Batch {
    asid: u32,
    uat_inner: Inner,
    deferred_tlbi: Option<Vec<(u64, u64)>>,
}
impl Batch {
    fn slot(&self) -> Option<u32> {
        Some(self.asid)
    }
    fn ttb(&self) -> u64 {
        self.asid as u64
    }
    __FLUSH__
}
#[derive(Clone, Debug, Default, PartialEq, Eq)]
struct Stats {
    decisions: u64,
    scans: usize,
    folds: u64,
    writes: u64,
    receipts: u64,
    doorbells: u64,
    peak_bytes: u64,
    worst_wait: u64,
    accepted: u64,
}
fn replay(n: usize, waits: usize, many: bool, delay: u64, sparse: bool) -> (u128, Stats, u64) {
    let count = if many { n.min(COMPUTE_PIPES) } else { 1 };
    let mut e = Engine {
        turn: 0,
        pending: Vec::with_capacity(n),
        long_compute_gap_ns: 0,
        session: Session(0),
    };
    let mut seed = SEED;
    let mut random = || {
        seed = seed.wrapping_mul(6364136223846793005).wrapping_add(1);
        seed >> 32
    };
    // Consume the work stream before varying queue counts or producer waits.
    let work: Vec<usize> = (0..n).map(|_| [1, 3, 4, 8][random() as usize % 4]).collect();
    let mut queues = vec![];
    let mut vms = vec![];
    let mut producers = vec![];
    let mut rings = vec![];
    let mut batches = vec![];
    for id in 0..count {
        queues.push(Arc::new(QueueState { priority: (random() % 4) as u32, ..Default::default() }));
        vms.push(Arc::new(Vm { id, status: Cell::new(0) }));
        rings.push(object::FwObject(Cell::new(QUEUE_CAP - 2)));
        // One active ASID per VM. Reproduce the bind slot and naming-root paths.
        let ranges =
            (1..=64).rev().map(|i| (i * 16384 * if sparse { 2 } else { 1 }, 16384)).collect();
        batches.push(Batch {
            asid: id as u32 + 1,
            deferred_tlbi: Some(ranges),
            uat_inner: Inner { firmware: UatFirmware::Handoff, m4_adopted: true },
        });
        for _ in 0..waits {
            let q = Arc::new(QueueState::default());
            q.published[RENDER].store(1, Ordering::Release);
            producers.push((delay + random() % 3, q));
        }
    }
    let mut accepted = vec![0u64; count];
    for (i, commands) in work.into_iter().enumerate() {
        let id = i % count;
        let mut orders = vec![];
        for _ in 0..commands {
            orders.push(Order::new([0, accepted[id]], [0; 2], [NONE; 2], [0; 2], COMPUTE).unwrap());
            accepted[id] += 1;
        }
        let fw_waits = producers[id * waits..(id + 1) * waits]
            .iter()
            .map(|(_, q)| Wait { queue: q.clone(), last_ordinal: [Some(1), None] })
            .collect();
        e.pending.push(Arc::new(Job {
            queue: queues[id].clone(),
            vm: vms[id].clone(),
            orders,
            commands: (0..commands).map(|_| Command::Compute(())).collect(),
            fw_waits,
            inputs: (),
            terminal_retired: AtomicBool::new(false),
            progress: Progress::new(commands),
        }));
    }
    let mut stats = Stats {
        accepted: accepted.iter().sum(),
        peak_bytes: count as u64 * u64::from(T6031_COMPUTE_SEEDS) * 4096,
        ..Stats::default()
    };
    let mut flights: VecDeque<(u64, Arc<Job>, u32, u32)> = VecDeque::with_capacity(n * 8);
    let mut tick = 0;
    let start = Instant::now();
    while !e.pending.is_empty() || !flights.is_empty() {
        if tick <= delay + 2 {
            for (due, q) in &producers {
                if *due == tick {
                    q.completed[RENDER].store(1, Ordering::Release);
                }
            }
        }
        while flights.front().is_some_and(|f| f.0 <= tick) {
            let (_, j, first, end) = flights.pop_front().unwrap();
            for i in first..end {
                j.command_retired(i).unwrap();
                stats.receipts += 1;
            }
        }
        if !e.pending.is_empty() {
            stats.decisions += 1;
            stats.scans += e.pending.len();
            if let Some(idx) = e.pick() {
                let j = e.pending[idx].clone();
                let first = j.progress.sent();
                j.check_command_dependencies(first).unwrap();
                let mut end = first + 1;
                while end < j.progress.count()
                    && j.can_fold_horizon_cmd(end, j.orders[(end - 1) as usize].sequence + 1)
                {
                    end += 1;
                    stats.folds += 1;
                }
                submit::post(&mut e, &rings[j.vm.id], end - first, &mut stats);
                for i in first..end {
                    j.command_published(i);
                }
                stats.worst_wait = stats.worst_wait.max(e.turn - j.progress.since());
                e.turn += 1;
                j.queue.turn.store(e.turn, Ordering::Release);
                j.progress.set_sent(end);
                j.progress.set_since(e.turn);
                if end == j.progress.count() {
                    e.pending.remove(idx);
                }
                flights.push_back((tick + delay, j, first, end));
            }
        }
        tick += 1;
        assert!(tick <= stats.accepted + delay * 2 + 4, "publication stalled");
    }
    for b in &mut batches {
        b.flush_deferred_tlbi();
    }
    let ns = start.elapsed().as_nanos();
    stats.doorbells = e.session.0;
    let ops = mem::OPS.with(|o| o.replace(0));
    assert_eq!(stats.receipts, stats.accepted);
    assert_eq!(stats.writes + stats.folds, stats.accepted);
    assert_eq!(stats.writes, stats.doorbells);
    for (q, want) in queues.iter().zip(accepted) {
        assert_eq!(q.completed[COMPUTE].load(Ordering::Acquire), want);
    }
    assert_eq!(ops, count as u64 * 2 * if sparse { 64 } else { 1 });
    (ns, stats, ops)
}
fn main() {
    let quick = std::env::args().any(|s| s == "--quick");
    let (warm, runs) = if quick { (1, 3) } else { (5, 30) };
    println!("# Host code only. Synthetic receipts and backing. No GPU timings.");
    println!("# seed={SEED:#x} warmups={warm} paired_runs={runs} page_bytes=16384");
    println!("pending,waits,vm_mode,flight_turns,span,ns_per_decision,decisions,scans,folds,ring_writes,doorbells,tlbi_ops,peak_backing_bytes,worst_wait_turns,accepted,receipts");
    for n in [1, 8, 64] {
        for w in [0, 1, 8] {
            for many in [false, true] {
                for delay in [1, 8] {
                    let mut times = [vec![], vec![]];
                    let mut expected = None;
                    let mut counts = [0; 2];
                    for run in 0..warm + runs {
                        for span in [run % 2, 1 - run % 2] {
                            let (ns, stats, ops) = replay(n, w, many, delay, span == 1);
                            assert_eq!(&stats, expected.get_or_insert(stats.clone()));
                            counts[span] = ops;
                            if run >= warm {
                                times[span].push(ns as f64 / stats.decisions as f64);
                            }
                        }
                    }
                    let s = expected.unwrap();
                    for (i, t) in times.iter_mut().enumerate() {
                        t.sort_by(f64::total_cmp);
                        let median = (t[(runs - 1) / 2] + t[runs / 2]) / 2.0;
                        println!(
                            "{n},{w},{},{delay},{},{median:.2},{},{},{},{},{},{},{},{},{},{}",
                            if many { "many" } else { "same" },
                            ["contiguous", "sparse"][i],
                            s.decisions,
                            s.scans,
                            s.folds,
                            s.writes,
                            s.doorbells,
                            counts[i],
                            s.peak_bytes,
                            s.worst_wait,
                            s.accepted,
                            s.receipts
                        );
                    }
                }
            }
        }
    }
}
'''


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('--quick', action='store_true', help='one warmup and three paired runs')
    args = parser.parse_args()
    scratch = Path(os.environ.get('TMPDIR', Path.home() / '.cache'))
    scratch.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=scratch, prefix='g16-compute-bench-') as directory:
        source = Path(directory) / 'bench.rs'
        binary = source.with_suffix('')
        source.write_text(extract())
        compiler = shlex.split(os.environ.get('RUSTC', 'rustc'))
        subprocess.run(compiler + ['--edition=2021', '-O', '-Dwarnings', str(source),
                                   '-o', str(binary)], check=True)
        subprocess.run([str(binary)] + (['--quick'] if args.quick else []), check=True)


if __name__ == '__main__':
    main()
