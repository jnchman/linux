#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-only OR MIT
"""Actual shared Rust TTBAT/generation helpers against the working C M4 contract."""
from pathlib import Path
import subprocess,json
from common import kernel_root, output_dir, rustc, unpack_fixtures
ROOT=kernel_root();OUT=output_dir()
uat=(ROOT/'drivers/gpu/drm/asahi/g16/uat.rs').read_text()
def body(source,marker):
 start=source.index(marker);i=source.index('{',start)+1;depth=1
 while depth:
  depth+=(source[i]=='{')-(source[i]=='}');i+=1
 return source[start:i]
unpack_fixtures(OUT)
mmu=(ROOT/'drivers/gpu/drm/asahi/mmu.rs').read_text()
helpers='\n'.join(body(mmu,x) for x in ['const fn binding_wire_generation(', 'const fn application_ttb1('])
r='''#![allow(dead_code)]\nconst TTBR_VALID:u64=1;const TTBR_ASID_SHIFT:usize=48;\n'''+helpers+'''
fn main(){
    let expected = std::fs::read(std::env::args().nth(1).unwrap()).unwrap();
    let words: Vec<u64> = expected.chunks_exact(8)
        .map(|b| u64::from_le_bytes(b.try_into().unwrap())).collect();
    let mut i = 0;
    for asid in 1usize..64 {
        for epoch in [0,1,254,255,256,257,u64::MAX] {
            let pa = 0x804000000 + asid as u64 * 0x4000;
            let tag = 1 | (asid as u64) << 48;
            assert_eq!(pa | tag, words[i]);
            assert_eq!(binding_wire_generation(epoch) as u64, words[i+1]);
            // The frozen C words still describe the reserved-RAM backend.
            assert_eq!(application_ttb1(None, asid), words[i+2]);
            assert_eq!(application_ttb1(Some(pa), asid), pa | tag);
            assert_eq!(application_ttb1(Some(0x808000000), asid), 0x808000000 | tag);
            i += 3;
        }
    }
    assert_eq!(i, words.len());
    println!("441 TTBAT/epoch cases with absent, shared and isolated upper roots");
}
'''

# Exercise the actual root lookup and invalidation dispatch even after the bind
# token is gone. Context zero is untagged and application contexts carry the ASID.
lookup=body(mmu,'fn contexts_naming_root(&self, ttb: u64, adopted: bool)')
invalidate=body(mmu,'fn tlbi_contexts_naming_root(&self, iova: u64, size: usize)')
extra=r"""
use core::sync::atomic::{AtomicU64,Ordering};
use core::cell::Cell;
#[derive(PartialEq)]enum UatFirmware{Handoff,PublishedRoots}
struct SlotTTBS{ttb0:AtomicU64}
struct Shared{slots:[SlotTTBS;64]}
impl Shared{fn ttbs(&self)->&[SlotTTBS]{&self.slots} __LOOKUP__}
struct Inner{firmware:UatFirmware,m4_adopted:bool,shared:Shared}
impl Inner{fn lock(&self)->&Shared{&self.shared}}
struct Owner{uat_inner:Inner,root:u64,invalidated:Cell<u64>}
impl Owner{
 fn ttb(&self)->u64{self.root}
 fn tlbi_context_mask(&self,_iova:u64,_size:usize,mask:u64){self.invalidated.set(mask)}
 __INVALIDATE__
}
mod mem{pub fn sync(){}}
__TAGGED_ROOT__
fn check_root_invalidation(){
 let root=0x804000000;
 let owner=Owner{uat_inner:Inner{firmware:UatFirmware::Handoff,m4_adopted:true,
  shared:Shared{slots:core::array::from_fn(|_|SlotTTBS{ttb0:AtomicU64::new(0)})}},root,invalidated:Cell::new(0)};
 for slot in [0,1,7,63]{owner.uat_inner.shared.slots[slot].ttb0.store(tagged_root(root,slot),Ordering::Relaxed);}
 owner.uat_inner.shared.slots[2].ttb0.store((root+0x4000)|1,Ordering::Relaxed);
 owner.tlbi_contexts_naming_root(0x7000000000,0x4000);
 assert_eq!(owner.invalidated.get(),1|2|128|(1u64<<63));
 // Closing a bind token does not clear its TTBAT root. The lookup still finds
 // that hardware context; replacing its root removes it from this mask.
 owner.uat_inner.shared.slots[1].ttb0.store((root+0x8000)|1,Ordering::Relaxed);
 owner.tlbi_contexts_naming_root(0x7000000000,0x4000);
 assert_eq!(owner.invalidated.get(),1|128|(1u64<<63));
 let mut owner=owner;owner.uat_inner.m4_adopted=false;
 owner.invalidated.set(0);owner.tlbi_contexts_naming_root(0,0x4000);
 assert_eq!(owner.invalidated.get(),0,"legacy handoff keeps its bind-slot invalidation");
 owner.uat_inner.firmware=UatFirmware::PublishedRoots;
 for slot in 0..64 {owner.uat_inner.shared.slots[slot].ttb0.store(0,Ordering::Relaxed);}
 for slot in [1,7,63]{owner.uat_inner.shared.slots[slot].ttb0.store(tagged_root(root,slot),Ordering::Relaxed);}
 owner.tlbi_contexts_naming_root(0,0x4000);assert_eq!(owner.invalidated.get(),2|128|(1u64<<63));
 println!("M4 context-0 and tagged user roots, context0, retired bind slots and tagged-root invalidation masks pass");
}
"""
extra=extra.replace('__LOOKUP__',lookup).replace('__INVALIDATE__',invalidate).replace('__TAGGED_ROOT__',body(mmu,'const fn tagged_root('))
r=r.replace('fn main(){','fn main(){check_root_invalidation();',1)+extra

(OUT/'check-vm-words.rs').write_text(r)
subprocess.run(rustc()+['--edition','2021',str(OUT/'check-vm-words.rs'),'-o',str(OUT/'check-vm-words')],check=True)
p=subprocess.run([str(OUT/'check-vm-words'),str(OUT/'vm-words.bin')],check=True,text=True,capture_output=True)
assert 'new_adopted_with_user_upper(dev, geometry, &regions, false)' in uat
assert 'user_upper' in body(mmu, 'fn new_adopted_inner('), 'missing isolated upper root'
assert 'binding.generation = binding_wire_generation(incarnation)' in mmu
print(p.stdout,end='');(OUT/'vm-words-tests.log').write_text(p.stdout)

# Compile the actual map transaction around a lock-checking PPL stand-in. The
# naming-root scan must never recursively acquire the mutex owned by this lease.
map_transaction = body(mmu, 'fn map_node(&mut self, node: &mm::Node<(), KernelMappingInner>, prot: Prot)')
lock_source = r'''
#![allow(dead_code, unused_variables)]
use std::{cell::Cell, rc::Rc, ops::{Range,Deref}};use std::sync::atomic::{AtomicBool,Ordering};
macro_rules! dev_err { ($($arg:tt)*) => {}; }
type Result<T=()> = std::result::Result<T,u32>;
const EOVERFLOW:u32=75;const EBUSY:u32=16;
#[derive(Clone,Copy)]struct Prot;
struct KernelMappingInner{mapped_size:usize}
mod mm {
    use super::*;
    pub struct Node<A,B>{pub start:u64,pub inner:B,pub marker:core::marker::PhantomData<A>}
    impl<A,B>Node<A,B>{pub fn start(&self)->u64{self.start}}
    impl<A,B>Deref for Node<A,B>{type Target=B;fn deref(&self)->&B{&self.inner}}
}
struct Uat{held:Cell<bool>,m4_adopted:bool,failed:AtomicBool}
struct Lease(Rc<Uat>);impl Drop for Lease{fn drop(&mut self){assert!(self.0.held.replace(false));}}
impl Uat{
    fn lock_m4_upper(self:&Rc<Self>,upper:bool)->Result<Lease>{assert!(upper);assert!(!self.held.replace(true),"recursive shared-UAT lock");Ok(Lease(self.clone()))}
}
struct Table{uat:Rc<Uat>,rolled_back:Cell<bool>,busy:bool}
impl Table{
    fn prepare_driver_map(&mut self,_r:Range<u64>)->Result{assert!(!self.uat.held.get(),"allocation under PPL");Ok(())}
    fn discard_partial_map(&mut self,_r:Range<u64>)->Result{assert!(self.uat.held.get(),"rollback outside PPL");self.rolled_back.set(true);Ok(())}
    // Another mapping's live leaves in the range refuse the map before any store.
    fn ensure_unmapped(&mut self,_r:Range<u64>)->Result{assert!(self.uat.held.get(),"live-leaf check outside PPL");if self.busy{Err(EBUSY)}else{Ok(())}}
}
struct Owner{uat_inner:Rc<Uat>,page_table:Table,is_kernel:bool,fail:bool,invalidations:Cell<u32>,stores:Cell<u32>}
impl Owner{
    fn mapping_mutation(&mut self){}
    fn map_node_prepared(&mut self,_n:&mm::Node<(),KernelMappingInner>,_p:Prot)->Result{
        assert!(self.uat_inner.held.get(),"live leaf stores outside PPL");self.stores.set(self.stores.get()+1);if self.fail{Err(5)}else{Ok(())}
    }
    fn tlbi_contexts_naming_root(&self,_va:u64,_size:usize){assert!(!self.uat_inner.held.get(),"naming-root lookup recursively locks UatShared");self.invalidations.set(self.invalidations.get()+1);}
    fn finish_failed_map(&self,va:u64,size:usize){self.tlbi_contexts_naming_root(va,size);}
    __MAP_TRANSACTION__
}
#[test]fn success_and_rollback_release_ppl_before_root_lookup(){
    for fail in [false,true]{
        let uat=Rc::new(Uat{held:Cell::new(false),m4_adopted:true,failed:AtomicBool::new(false)});
        let mut owner=Owner{uat_inner:uat.clone(),page_table:Table{uat:uat.clone(),rolled_back:Cell::new(false),busy:false},is_kernel:true,fail,invalidations:Cell::new(0),stores:Cell::new(0)};
        let node=mm::Node{start:0xfffffc2000000000,inner:KernelMappingInner{mapped_size:0x4000},marker:core::marker::PhantomData};
        assert_eq!(owner.map_node(&node,Prot),if fail{Err(5)}else{Ok(())});
        assert!(!uat.held.get());assert_eq!(owner.page_table.rolled_back.get(),fail);assert_eq!(owner.invalidations.get(),1);
    }
}
#[test]fn a_live_range_is_refused_before_any_store_and_releases_ppl(){
    let uat=Rc::new(Uat{held:Cell::new(false),m4_adopted:true,failed:AtomicBool::new(false)});
    let mut owner=Owner{uat_inner:uat.clone(),page_table:Table{uat:uat.clone(),rolled_back:Cell::new(false),busy:true},is_kernel:true,fail:false,invalidations:Cell::new(0),stores:Cell::new(0)};
    let node=mm::Node{start:0xfffffc2000000000,inner:KernelMappingInner{mapped_size:0x4000},marker:core::marker::PhantomData};
    assert_eq!(owner.map_node(&node,Prot),Err(EBUSY));
    assert!(!uat.held.get());assert_eq!(owner.stores.get(),0);assert!(!owner.page_table.rolled_back.get());
    assert_eq!(owner.invalidations.get(),0);assert!(!uat.failed.load(Ordering::Acquire));
}
'''.replace('__MAP_TRANSACTION__',map_transaction)
lock_unit=OUT/'map-node-lock.rs';lock_unit.write_text(lock_source)
subprocess.run(rustc()+['--edition=2021','--test',str(lock_unit),'-o',str(OUT/'map-node-lock')],check=True)
subprocess.run([str(OUT/'map-node-lock')],check=True)
print('Production kernel-map success/rollback keeps leaf mutations under PPL and scans naming roots only after releasing its mutex')

# Replay the real unmap batch, including its error exit, with a recorded TLBI
# backend. Model one bind slot and two additional aliases (including context 0).
memory = (ROOT/'drivers/gpu/drm/asahi/mem.rs').read_text()
batch = r'''
#![allow(dead_code)]
use std::ops::{Deref, DerefMut};
const UAT_NUM_CTX: usize = 64;
const GFP_KERNEL: usize = 0;
type Result = std::result::Result<(), i32>;
const PAGE:u64 = 16384;
#[derive(Debug,PartialEq)]
enum Op { Sync, Range(u8,usize,usize), Whole(u8), Done }
use Op::*;
static LOG: std::sync::Mutex<Vec<Op>> = std::sync::Mutex::new(Vec::new());
mod mem {
    use super::*;
    __GLOBAL_BIT__
    __GLOBAL__
    pub fn sync(){ LOG.lock().unwrap().push(Sync); }
    pub fn tlbi_asid(a:u8){ LOG.lock().unwrap().push(Whole(a)); }
    pub fn tlbi_range(a:u8,v:usize,n:usize){ LOG.lock().unwrap().push(Range(a,v,n)); }
    pub use tlbi_range as tlbi_range_or_asid;
}
struct KVec<T>(Vec<T>,bool);
impl<T> KVec<T> {
    fn new()->Self { Self(Vec::new(),false) }
    fn push(&mut self,v:T,_flags:usize)->Result {
        if self.1 { return Err(12); }
        self.0.push(v); Ok(())
    }
}
impl<T> Deref for KVec<T> { type Target=Vec<T>; fn deref(&self)->&Vec<T>{&self.0} }
impl<T> DerefMut for KVec<T> { fn deref_mut(&mut self)->&mut Vec<T>{&mut self.0} }
__LIMIT__
__MERGE__
#[derive(PartialEq)]
enum UatFirmware { Handoff, PublishedRoots }
impl UatFirmware { fn is_no_peer(&self)->bool {false} }
struct Inner { firmware:UatFirmware, m4_adopted:bool }
impl Inner {
    fn lock(&self)->&Self {self}
    fn contexts_naming_root(&self,_:u64,_:bool)->u64 { 1 | (1<<7) | (1<<63) }
}
struct Guard;
impl Drop for Guard { fn drop(&mut self){LOG.lock().unwrap().push(Done);} }
struct VmInner { uat_inner:Inner, deferred_tlbi:Option<KVec<(u64,u64)>> }
impl VmInner {
    fn mapping_addition(&mut self)->Guard {Guard}
    fn slot(&self)->Option<u32>{Some(7)}
    fn ttb(&self)->u64{0x804000000}
    __METHODS__
}
__BATCH__
impl UnmapBatch for VmInner {fn inner(&mut self)->&mut Self {self}}
fn main(){
    let mut vm=VmInner{uat_inner:Inner{firmware:UatFirmware::Handoff,m4_adopted:true},
                       deferred_tlbi:None};
    for count in [63,64,65] {
        for global in [false,true] {
            let mut spans:Vec<_>=(0..count).map(|i| (i*4*PAGE,2*PAGE)).collect();
            if global { spans.last_mut().unwrap().0=0xfffffc2000000000; }
            let result=vm.with_deferred_tlbi(|v|{
                for &(va,_) in spans.iter().rev() {
                    v.invalidate_or_defer(va+PAGE,PAGE);
                    v.invalidate_or_defer(va,PAGE);
                    v.invalidate_or_defer(va,PAGE);
                }
                Err(5) // A later unmap failed. Flush the earlier removals anyway.
            });
            assert_eq!(result,Err(5));
            assert!(vm.deferred_tlbi.is_none());
            let whole=count>64 && !global;
            let mut expected=vec![];
            for aliases in [&[7][..],&[0,7,63][..]] {
                expected.push(Sync);
                for &a in aliases {
                    if whole {
                        if aliases.len()==1 || a!=7 { expected.push(Whole(a)); }
                    } else {
                        for &(va,n) in &spans { expected.push(Range(a,va as usize,n as usize)); }
                    }
                }
                expected.push(Sync);
            }
            expected.push(Done);
            assert_eq!(std::mem::take(&mut *LOG.lock().unwrap()),expected);
        }
    }
    vm.with_deferred_tlbi(|v|{
        v.deferred_tlbi.as_mut().unwrap().1=true;
        v.invalidate_or_defer(0,16384);
        assert_eq!(*LOG.lock().unwrap(),[Sync,Range(7,0,16384),Sync,Sync,
            Range(0,0,16384),Range(7,0,16384),Range(63,0,16384),Sync]);
        Ok(())
    }).unwrap();
    println!("63/64/65 merged ranges, global leaves, partial failure and immediate fallback pass");
}
'''
batch = batch.replace('__LIMIT__', next(line for line in mmu.splitlines()
                                        if line.startswith('const DEFERRED_TLBI_MAX_RANGES:')))
batch = batch.replace('__GLOBAL_BIT__', next(line for line in memory.splitlines()
                                             if line.startswith('const UAT_UPPER_HALF:')))
batch = batch.replace('__GLOBAL__', body(memory, 'pub(crate) fn may_be_global('))
batch = batch.replace('__MERGE__', body(mmu, 'fn merge_tlbi_ranges('))
batch = batch.replace('__BATCH__', body(mmu, 'trait UnmapBatch'))
batch = batch.replace('__METHODS__', '\n'.join(body(mmu, 'fn '+name+'(') for name in (
    'tlbi_range', 'tlbi_context_mask', 'tlbi_contexts_naming_root',
    'invalidate_or_defer', 'flush_deferred_tlbi')))
unit = OUT/'tlbi-batch.rs'
unit.write_text(batch)
subprocess.run(rustc()+['--edition=2021',str(unit),'-o',str(unit.with_suffix(''))],check=True)
subprocess.run([str(unit.with_suffix(''))],check=True)
