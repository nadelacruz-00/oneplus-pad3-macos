// SPDX-License-Identifier: BSD-2-Clause-Patent
//! A virtual machine on the tablet's Gunyah hypervisor, through the driver Sm8750Gunyah. The hypervisor runs the vCPUs, their
//! interrupt controller, timers and PSCI; what is left to the caller is the guest's memory and its MMIO devices.

mod tree;

use std::ffi::{c_char, c_void};
use std::io;
use std::ops::Range;
use std::ptr::{null, null_mut};

/// RAM is a multiple of this: SM8750_GUNYAH_CHUNK, drivers/soc/virt/Sm8750GunyahClient.h, like the numbers below.
pub const RAM_UNIT: u64 = 2 << 20;

// External methods.
const CREATE: u32 = 0;
const START: u32 = 1;
// External traps.
const RUN: u32 = 0;
const RING: u32 = 1;

const EVENT_NONE: u64 = 0;
const EVENT_READ: u64 = 1;
const EVENT_WRITE: u64 = 2;
const EXIT_OFF: u64 = 1;
const EXIT_RESET: u64 = 2;

#[link(name = "IOKit", kind = "framework")]
extern "C" {
    fn IOServiceMatching(name: *const c_char) -> *mut c_void;
    fn IOServiceGetMatchingService(port: u32, matching: *mut c_void) -> u32;
    fn IOServiceOpen(service: u32, task: u32, kind: u32, connection: *mut u32) -> i32;
    fn IOServiceClose(connection: u32) -> i32;
    fn IOObjectRelease(object: u32) -> i32;
    fn IOConnectCallMethod(
        connection: u32,
        selector: u32,
        input: *const u64,
        inputs: u32,
        blob: *const c_void,
        blob_bytes: usize,
        output: *mut u64,
        outputs: *mut u32,
        out_blob: *mut c_void,
        out_blob_bytes: *mut usize,
    ) -> i32;
    fn IOConnectTrap2(connection: u32, index: u32, first: usize, second: usize) -> i32;
}

extern "C" {
    static mach_task_self_: u32;
}

/// The guest's GICv3: the distributor and a redistributor for each vCPU, right below `top`.
#[derive(Clone, Copy)]
pub struct Gic {
    pub dist: u64,
    pub redists: u64,
    pub vcpus: u32,
}

impl Gic {
    pub const DIST_BYTES: u64 = 0x1_0000;
    pub const REDIST_BYTES: u64 = 0x2_0000;

    pub fn below(top: u64, vcpus: u32) -> Self {
        let redists = top - u64::from(vcpus) * Self::REDIST_BYTES;
        Self { dist: redists - Self::DIST_BYTES, redists, vcpus }
    }
}

/// Where the guest finds what. RAM lies between 1 and 64 GiB, except the first page, which the resource manager takes for itself;
/// accesses below 1 GiB, outside the GIC, are MMIO.
pub struct Config {
    pub gic: Gic,
    /// The interrupts that `Machine::ring` can raise, all of them SPIs, by their number at the GIC.
    pub irqs: Range<u32>,
    pub ram: Range<u64>,
    /// The first vCPU starts at the image's first byte. The guest gets a private copy of it.
    pub image: u64,
}

pub enum Exit {
    /// The guest read `bytes` bytes at `address`; the next `run` takes the answer.
    Read { address: u64, bytes: usize },
    Write { address: u64, bytes: usize, value: u64 },
    Off,
    Reset,
    /// The guest crashed, or the machine was stopped.
    Failed,
}

/// Sm8750GunyahEvent.
#[repr(C)]
#[derive(Default)]
struct Event {
    event: u64,
    address: u64,
    width: u64,
    value: u64,
}

/// Dropping it, or the end of the process, takes the machine down.
pub struct Machine {
    connection: u32,
}

impl Machine {
    pub fn new() -> io::Result<Self> {
        let mut connection = 0;
        // SAFETY: plain IOKit calls; IOServiceGetMatchingService consumes the dictionary.
        let status = unsafe {
            let service = IOServiceGetMatchingService(0, IOServiceMatching(c"Sm8750Gunyah".as_ptr()));
            if service == 0 {
                return Err(io::Error::new(io::ErrorKind::NotFound, "this system has no driver for virtual machines"));
            }
            let status = IOServiceOpen(service, mach_task_self_, 0, &mut connection);
            IOObjectRelease(service);
            status
        };
        check("open", status).map(|()| Self { connection })
    }

    /// Gives the guest its RAM and maps it at `host`, zeroed, in place of what is there. It stays mapped after the machine is gone.
    ///
    /// # Safety
    ///
    /// The `bytes` at `host` are a mapping of the caller's, whose contents it gives up.
    pub unsafe fn map_ram(&self, host: *mut u8, bytes: u64) -> io::Result<()> {
        if bytes % RAM_UNIT != 0 {
            return Err(io::Error::new(io::ErrorKind::InvalidInput, "the memory size must be a multiple of 2 MiB"));
        }
        self.call::<0>("allocate guest memory", CREATE, &[bytes, host as u64], &[]).map(|_| ())
    }

    /// Writes to RAM from before this call are what the guest sees; from here on it is shared with a running guest.
    pub fn start(&self, config: &Config, image: &[u8]) -> io::Result<()> {
        let offset = image.len().next_multiple_of(RAM_UNIT as usize);
        // The resource manager adds to its tree in place.
        let mut parcel = vec![0; offset + RAM_UNIT as usize];
        let tree = tree::build(config, parcel.len() as u64).map_err(io::Error::other)?;
        parcel[..image.len()].copy_from_slice(image);
        parcel[offset..offset + tree.len()].copy_from_slice(&tree);
        let [vcpus] = self.call("start the machine", START, &[offset as u64, RAM_UNIT], &parcel)?;
        if vcpus != u64::from(config.gic.vcpus) {
            return Err(io::Error::other(format!("the machine has {vcpus} vCPUs instead of {}", config.gic.vcpus)));
        }
        Ok(())
    }

    /// Runs a vCPU on this thread until it needs the caller. `answer` is what the last read is answered with, otherwise 0.
    pub fn run(&self, vcpu: u32, answer: u64) -> io::Result<Exit> {
        let mut e = Event { value: answer, ..Default::default() };
        loop {
            // SAFETY: the driver reads and writes one Event.
            check("run a vCPU", unsafe { IOConnectTrap2(self.connection, RUN, vcpu as usize, &raw mut e as usize) })?;
            let Event { event, address, width, value } = e;
            let bytes = width as usize;
            return Ok(match event {
                EVENT_NONE => continue,
                EVENT_READ => Exit::Read { address, bytes },
                EVENT_WRITE => Exit::Write { address, bytes, value },
                _ if value == EXIT_OFF => Exit::Off,
                _ if value == EXIT_RESET => Exit::Reset,
                _ => Exit::Failed,
            });
        }
    }

    /// Raises an interrupt of `Config::irqs`, as an edge.
    pub fn ring(&self, irq: u32) -> io::Result<()> {
        // SAFETY: takes numbers only.
        check("raise an interrupt", unsafe { IOConnectTrap2(self.connection, RING, irq as usize, 0) })
    }

    fn call<const N: usize>(&self, what: &str, selector: u32, input: &[u64], blob: &[u8]) -> io::Result<[u64; N]> {
        let mut output = [0; N];
        let mut outputs = N as u32;
        let blob_at = if blob.is_empty() { null() } else { blob.as_ptr().cast() };
        loop {
            // SAFETY: the lengths are those of the slices.
            let status = unsafe {
                IOConnectCallMethod(self.connection, selector, input.as_ptr(), input.len() as u32, blob_at, blob.len(),
                                    output.as_mut_ptr(), &mut outputs, null_mut(), null_mut())
            };
            if status as u32 != ABORTED {
                return check(what, status).map(|()| output);
            }
        }
    }
}

impl Drop for Machine {
    fn drop(&mut self) {
        // SAFETY: the connection is this object's own.
        unsafe { IOServiceClose(self.connection) };
    }
}

// IOKit/IOReturn.h
const ABORTED: u32 = 0xe000_02eb; // a signal came while the call waited

fn check(what: &str, status: i32) -> io::Result<()> {
    let why = match status as u32 {
        0 => return Ok(()),
        0xe000_02c1 => "the program lacks the entitlement com.apple.security.hypervisor".into(),
        0xe000_02bd | 0xe000_02be => "not enough free memory; give the virtual machine less, or close other programs".into(),
        other => format!("0x{other:x}, see the kernel's log"),
    };
    Err(io::Error::other(format!("cannot {what}: {why}")))
}
