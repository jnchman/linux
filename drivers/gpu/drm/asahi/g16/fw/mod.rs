// SPDX-License-Identifier: GPL-2.0-only OR MIT
#![allow(
    dead_code,
    reason = "Firmware layout catalog also describes fields used by host wire regressions."
)]

//! M4 firmware 25G83 and 26B123 structures.
//!
//! Layouts of the records, work images and objects the host shares with the qualified 25G83 firmware,
//! in the style of `g17/fw`: `#[repr(C)]` structures with `static_assert!` offsets where the
//! layout is a fixed record, and offset constants where the driver writes sparse words into a
//! larger image. Nothing here allocates, locks or publishes.
//!
//! What differs in another firmware ABI is held per file as `V25G83` / `V26B123` constants;
//! [`FwAbi`] selects them.

pub(crate) mod buffer;
pub(crate) mod channels;
pub(crate) mod graph;
pub(crate) mod initdata;
pub(crate) mod work;

use super::hw::FwAbi;

impl FwAbi {
    /// The device-control opcodes the host sends.
    pub(crate) const fn devctl(self) -> &'static channels::devctl::Opcodes {
        match self {
            FwAbi::V25G83 => &channels::devctl::V25G83,
            FwAbi::V26B123 | FwAbi::V26B123G15S | FwAbi::V26B123G15C => &channels::devctl::V26B123,
        }
    }

    /// The parameter-buffer manager layout.
    pub(crate) const fn pb_manager(self) -> &'static buffer::pb_manager::Layout {
        match self {
            FwAbi::V25G83 | FwAbi::V26B123 => &buffer::pb_manager::V25G83,
            FwAbi::V26B123G15S | FwAbi::V26B123G15C => &buffer::pb_manager::V26B123_G15S,
        }
    }

    /// The queue-info header.
    pub(crate) const fn qinfo(self) -> &'static graph::qinfo::Layout {
        match self {
            FwAbi::V25G83 => &graph::qinfo::V25G83,
            FwAbi::V26B123 => &graph::qinfo::V26B123,
            FwAbi::V26B123G15S | FwAbi::V26B123G15C => &graph::qinfo::V26B123_G15S,
        }
    }

    /// The TA work.
    pub(crate) const fn ta(self) -> &'static work::ta::Layout {
        match self {
            FwAbi::V25G83 => &work::ta::V25G83,
            FwAbi::V26B123 => &work::ta::V26B123,
            FwAbi::V26B123G15S | FwAbi::V26B123G15C => &work::ta::V26B123_G15S,
        }
    }

    /// The FS work.
    pub(crate) const fn fs(self) -> &'static work::fs::Layout {
        match self {
            FwAbi::V25G83 => &work::fs::V25G83,
            FwAbi::V26B123 => &work::fs::V26B123,
            FwAbi::V26B123G15S => &work::fs::V26B123_G15S,
            FwAbi::V26B123G15C => &work::fs::V26B123_G15C,
        }
    }

    /// The compute work.
    pub(crate) const fn compute(self) -> &'static work::compute::Layout {
        match self {
            FwAbi::V25G83 => &work::compute::V25G83,
            FwAbi::V26B123 => &work::compute::V26B123,
            FwAbi::V26B123G15S => &work::compute::V26B123_G15S,
            FwAbi::V26B123G15C => &work::compute::V26B123_G15C,
        }
    }
}

/// Wire extents of the 26B123 G15C ABI, checked by the compiler: InitData object sizes, the root
/// and runtime pointer offsets, the register map, and the TA/FS/compute work and sequence
/// offsets a four-cluster start writes. The two mirror records hold bytes only, so they have the
/// wire's (unaligned) offsets.
mod g15c_wire {
    use super::initdata::{self as wire, id};
    use super::work::{compute, fs, ta};
    use core::mem::{offset_of, size_of};

    #[repr(C)]
    struct RootWire {
        version: [u8; 8],
        brn: [u8; 8],
        reserved10: [u8; 8],
        runtime: [u8; 8],
        globals: [u8; 8],
        mmu: [u8; 0x80],
        control: [u8; 8],
        firmware_data: [u8; 8],
        power: [u8; 8],
        dynamic: [u8; 8],
    }

    #[repr(C)]
    struct RuntimeTail {
        first: [u8; 0x479],
        power_config: [u8; 8],
        rest: [u8; 0x37],
    }

    const _: () = {
        let l = &wire::G15C_26B123;
        let sizes = [
            0xc8, 0x4000, 0x4b8, 0x1254, 0x20, 0xedd0, 0x698, 0x4000, 0x2790, 0x9c68, 0x88, 0xc18,
            0x1248, 0xe10, 0x60, 0x1b0, 0x28800, 0x79800, 0x4000, 0x30, 0x4000, 0x30, 0x9000, 0x30,
            0x4800, 4, 0x30, 0x4800, 0x4000, 0x4000, 0x4000,
        ];
        let mut i = 0;
        while i < wire::OBJECT_COUNT {
            assert!(l.object_size[i] == sizes[i]);
            i += 1;
        }
        assert!(wire::layout_fits(l) && wire::OBJECT_COUNT == 31);
        assert!(l.version == 0x0c8a836f049604b8 && l.voltage_lanes == 4);
        assert!(size_of::<RootWire>() == sizes[id::ROOT]);
        assert!(offset_of!(RootWire, version) == 0 && offset_of!(RootWire, brn) == 8);
        assert!(offset_of!(RootWire, runtime) == 0x18 && offset_of!(RootWire, globals) == 0x20);
        assert!(
            offset_of!(RootWire, control) == 0xa8 && offset_of!(RootWire, firmware_data) == 0xb0
        );
        assert!(offset_of!(RootWire, power) == 0xb8 && offset_of!(RootWire, dynamic) == 0xc0);
        assert!(size_of::<RuntimeTail>() == sizes[id::RUNTIME]);
        assert!(offset_of!(RuntimeTail, power_config) == l.power_config && l.power_config == 0x479);
        assert!(0x640 + l.register_slots * wire::LOADER_STRIDE == 0xfa0);
        assert!(wire::LOADER_COUNT == 42 && l.register_slots == 60);

        let ta = &ta::V26B123_G15S;
        let fs = &fs::V26B123_G15C;
        let c = &compute::V26B123_G15C;
        assert!(ta::WORK_SIZE == 0x940 && ta::SEQ_SIZE == 0x300);
        assert!(fs::WORK_SIZE == 0xca0 && fs.seq_size == 0x340);
        assert!(compute::WORK_SIZE == 0x2000 && compute::SEQ_SIZE == 0x300);
        assert!(ta.completion == 0x91f && ta.auxiliary == 0x92f);
        assert!(fs.completion == 0xc67 && fs.auxiliary == 0xc77 && fs.flag == 0xc8b);
        assert!(fs.ts_start == 0x1e4 && fs.finalize == 0x280 && fs.compact_finalize);
        assert!(fs.finalize + 0xb4 + 4 <= fs.seq_size);
        assert!(compute::GENERATION + c.generation_bytes == c.completion && c.completion == 0x893);
        assert!(c.auxiliary == 0x8a3 && c.target == 0x8b3 && c.cached == 0x8e0);
        assert!(c.preempt_tail == 0x2980 && c.preempt_tail + 0x20 <= compute::PREEMPT_SIZE as u64);
        assert!(c.context_store_size == 0x80000);
        assert!(c.context_store_offsets[0] == 0 && c.context_store_offsets[1] == 0x3c400);
        assert!(c.context_store_offsets[2] == 0x78800 && c.context_store_offsets[3] == 0x7a800);
        assert!(c.context_store_offsets[3] + 4 * 0x800 <= c.context_store_size as u64);
        assert!(c.uma_ptc == 0x6000400020 && c.dupm == 0x3c000000140);
    };
}
