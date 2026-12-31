// SPDX-License-Identifier: BSD-2-Clause-Patent
//! Runs a guest of a few instructions, without firmware or devices: `check [MiB] [vCPUs]`. It checks that the guest runs from shared
//! memory, that both sides see each other's writes in every 2 MiB of it, interrupts, PSCI and the end of the machine, and times what
//! every device costs: an exit to this program, and an interrupt to a sleeping vCPU.

use std::sync::atomic::{AtomicU64, Ordering::SeqCst};
use std::sync::{mpsc, Mutex};
use std::time::{Duration, Instant};

use gunyah::{Config, Exit, Gic, Machine, RAM_UNIT};

const RAM: u64 = 0x8000_0000;
const IMAGE: u64 = 0x4020_0000;
const PORT: u64 = 0x0a00_0000;
const CODE: usize = 0x1_0000;
const PROBE: usize = 0x1000; // in every 2 MiB
const EXITS: u64 = 100_000;
const INTERRUPTS: u64 = 1_000;
const IRQ: u32 = 32;

// The port's registers.
const MISMATCHES: u64 = PORT;
const PSCI: u64 = PORT + 8;
const CPU_ON: u64 = PORT + 16;
const GICD_TYPER: u64 = PORT + 24;
const RING_ME: u64 = PORT + 32;
const RUNG: u64 = PORT + 40;
const PING: u64 = PORT + 48;
const PINGED: u64 = PORT + 56;
const FINISHED: u64 = PORT + 64;

extern "C" {
    static image: [u8; 12];
    static code: u8;
    static code_end: u8;
}

// The MMU stays off, so the guest's accesses bypass the caches. RAM starts with: where the code is, bytes of RAM, vCPUs, exits,
// interrupts, distributor, redistributors, port.
std::arch::global_asm!(
    ".p2align 2",
    "_image:",
    "mov x19, #0x80000000",
    "ldr x20, [x19]",
    "br x20",
    "_code:",
    "mov x19, #0x80000000",
    "ldp x21, x22, [x19, #8]",
    "ldp x23, x24, [x19, #24]",
    "ldp x25, x26, [x19, #40]",
    "ldr x27, [x19, #56]",
    "mrs x28, mpidr_el1",
    "and x28, x28, #0xff",
    "cbnz x28, 6f",
    // every 2 MiB holds its own address
    "mov x0, #0",
    "add x1, x19, #0x1000",
    "add x2, x19, x21",
    "1: ldr x3, [x1]",
    "cmp x3, x1",
    "cinc x0, x0, ne",
    "mvn x3, x1",
    "str x3, [x1]",
    "dc civac, x1",
    "add x1, x1, #0x200000",
    "cmp x1, x2",
    "b.lo 1b",
    "dsb sy",
    "str x0, [x27]",
    "mov w0, #0x84000000", // PSCI_VERSION
    "smc #0",
    "str x0, [x27, #8]",
    "ldr w0, [x25, #4]",
    "str x0, [x27, #24]",
    // the first SPI, as an edge to this vCPU
    "mov w0, #0x13",
    "str w0, [x25]",
    "mov w0, #1",
    "str w0, [x25, #0x84]",
    "mov w0, #0xa0",
    "strb w0, [x25, #0x420]",
    "mov w0, #2",
    "str w0, [x25, #0xc08]",
    "add x1, x25, #0x6000",
    "str xzr, [x1, #0x100]",
    "mov w0, #1",
    "str w0, [x25, #0x104]",
    "str wzr, [x26, #0x14]",
    "2: ldr w0, [x26, #0x14]",
    "tbnz w0, #2, 2b",
    "mov x0, #1",
    "msr S3_0_C12_C12_5, x0", // ICC_SRE_EL1
    "isb",
    "mov x0, #0xf0",
    "msr S3_0_C4_C6_0, x0", // ICC_PMR_EL1
    "mov x0, #1",
    "msr S3_0_C12_C12_7, x0", // ICC_IGRPEN1_EL1
    "isb",
    "3: str x24, [x27, #32]",
    "4: wfi",
    "mrs x0, S3_0_C12_C12_0", // ICC_IAR1_EL1
    "cmp x0, #1023",
    "b.eq 4b",
    "str x0, [x27, #40]",
    "msr S3_0_C12_C12_1, x0", // ICC_EOIR1_EL1
    "subs x24, x24, #1",
    "b.ne 3b",
    // exits: of this vCPU alone, then of all at once
    "bl 7f",
    "mov x24, #1",
    "5: cmp x24, x22",
    "b.hs 6f",
    "movz x0, #0xc400, lsl #16", // CPU_ON
    "movk x0, #3",
    "mov x1, x24",
    "ldr x2, [x19]",
    "smc #0",
    "str x0, [x27, #16]",
    "add x24, x24, #1",
    "b 5b",
    "6: bl 7f",
    "cbnz x28, 8f",
    "9: ldr x0, [x27, #64]",
    "cmp x0, x22",
    "b.lo 9b",
    "mov w0, #0x84000000", // SYSTEM_OFF
    "add w0, w0, #8",
    "smc #0",
    "8: mov w0, #0x84000000", // CPU_OFF
    "add w0, w0, #2",
    "smc #0",
    "7: mov x5, x23",
    "2: ldr x0, [x27, #48]",
    "subs x5, x5, #1",
    "b.ne 2b",
    "mrs x0, mpidr_el1",
    "str x0, [x27, #56]",
    "ret",
    "_code_end:",
);

fn main() {
    // Without the others' vCPUs, a thread would wait for its own forever.
    let report = std::panic::take_hook();
    std::panic::set_hook(Box::new(move |info| {
        report(info);
        std::process::exit(1);
    }));

    let mut args = std::env::args().skip(1).map(|a| a.parse::<u64>().expect("a number"));
    let bytes = args.next().unwrap_or(4096) << 20;
    let vcpus = args.next().unwrap_or(8) as u32;

    // SAFETY: a new mapping, which nothing else knows; the guest's code is position independent.
    let ram = unsafe {
        let at = libc::mmap(std::ptr::null_mut(), bytes as usize, libc::PROT_NONE, libc::MAP_ANON | libc::MAP_PRIVATE, -1, 0);
        assert_ne!(at, libc::MAP_FAILED);
        at.cast::<u8>()
    };
    let machine = Machine::new().expect("machine");
    let begun = Instant::now();
    unsafe { machine.map_ram(ram, bytes) }.expect("RAM");
    println!("{} MiB of RAM in {:.0?}", bytes >> 20, begun.elapsed());

    let gic = Gic::below(PORT, vcpus);
    let word = |at: u64| unsafe { ram.add(at as usize).cast::<u64>() };
    let probes = || (PROBE as u64..bytes).step_by(RAM_UNIT as usize);
    unsafe {
        for at in probes() {
            assert_eq!(word(at).read_volatile(), 0, "RAM is not zeroed at {at:#x}");
            word(at).write_volatile(RAM + at);
        }
        let boot = [RAM + CODE as u64, bytes, vcpus.into(), EXITS, INTERRUPTS, gic.dist, gic.redists, PORT];
        word(0).copy_from(boot.as_ptr(), boot.len());
        let start = &raw const code;
        ram.add(CODE).copy_from(start, (&raw const code_end).offset_from(start) as usize);
    }
    let config = Config { gic, irqs: IRQ..IRQ + 32, ram: RAM..RAM + bytes, image: IMAGE };
    let begun = Instant::now();
    machine.start(&config, unsafe { &image }).expect("start");
    println!("{vcpus} vCPUs started in {:.0?}", begun.elapsed());

    let finished = AtomicU64::new(0);
    let rung = Mutex::new((Instant::now(), Vec::new()));
    let (ask, asked) = mpsc::channel::<()>();
    std::thread::scope(|scope| {
        scope.spawn(|| {
            for () in asked {
                std::thread::sleep(Duration::from_micros(200)); // until the vCPU sleeps
                rung.lock().unwrap().0 = Instant::now();
                machine.ring(IRQ).expect("ring");
            }
        });
        for vcpu in 0..vcpus {
            let (machine, finished, rung, ask) = (&machine, &finished, &rung, ask.clone());
            scope.spawn(move || {
                let mut answer = 0;
                let mut first = None;
                loop {
                    match machine.run(vcpu, std::mem::take(&mut answer)).expect("run") {
                        Exit::Read { address: PING, .. } => {
                            first.get_or_insert_with(Instant::now);
                        }
                        Exit::Read { address: FINISHED, .. } => answer = finished.load(SeqCst) - 1, // the first vCPU's round alone
                        Exit::Write { address: PINGED, value, .. } => {
                            let each = first.take().unwrap().elapsed() / EXITS as u32;
                            println!("vCPU {vcpu}, MPIDR {value:#x}: {each:?} for an exit");
                            finished.fetch_add(1, SeqCst);
                        }
                        Exit::Write { address: RING_ME, .. } => ask.send(()).unwrap(),
                        Exit::Write { address: RUNG, value, .. } => {
                            let mut rung = rung.lock().unwrap();
                            assert_eq!(value, IRQ.into(), "wrong interrupt");
                            let took = rung.0.elapsed();
                            rung.1.push(took);
                            if rung.1.len() as u64 == INTERRUPTS {
                                rung.1.sort();
                                let at = |percent| rung.1[rung.1.len() * percent / 100];
                                println!("an interrupt in {:?}, 99% within {:?}", at(50), at(99));
                            }
                        }
                        Exit::Write { address: MISMATCHES, value, .. } => assert_eq!(value, 0, "the guest does not see RAM as written"),
                        Exit::Write { address: PSCI, value, .. } => println!("PSCI_VERSION: {value:#x}"),
                        Exit::Write { address: CPU_ON, value, .. } => assert_eq!(value as i64, 0, "PSCI CPU_ON"),
                        Exit::Write { address: GICD_TYPER, value, .. } => println!("GICD_TYPER: {value:#x}"),
                        Exit::Off => break,
                        Exit::Read { address, .. } | Exit::Write { address, .. } => panic!("unexpected access at {address:#x}"),
                        Exit::Reset | Exit::Failed => panic!("the guest did not turn itself off"),
                    }
                }
            });
        }
        drop(ask);
    });
    for at in probes() {
        assert_eq!(unsafe { word(at).read_volatile() }, !(RAM + at), "the guest's write is missing at {at:#x}");
    }
    let begun = Instant::now();
    drop(machine);
    println!("taken down in {:.0?}: all good", begun.elapsed());
}
