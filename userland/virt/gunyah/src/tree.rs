// SPDX-License-Identifier: BSD-2-Clause-Patent
//! The device tree from which the resource manager builds the machine. The guest has its own, from the caller. The nodes are those of
//! linux-sm8750's guests; `shm` is crosvm's fdt_create_shm_device (hypervisor/src/gunyah/aarch64.rs), for all of RAM.

use vm_fdt::{Error, FdtWriter};

use crate::{Config, Gic};

/// SM8750_GUNYAH_RAM_LABEL, drivers/soc/virt/Sm8750GunyahClient.h
const RAM_LABEL: u32 = 0x52_41_4d;
const GIC: u32 = 1;   // phandle
const SPI: u32 = 0;
const EDGE_RISING: u32 = 1;

/// `parcel` is the size of what is lent to the guest: the image and this tree.
pub fn build(config: &Config, parcel: u64) -> Result<Vec<u8>, Error> {
    let mut t = FdtWriter::new()?;
    let root = t.begin_node("")?;
    t.property_u32("#address-cells", 2)?;
    t.property_u32("#size-cells", 2)?;
    t.property_u32("interrupt-parent", GIC)?;

    // The resource manager describes the image here, by this name.
    let node = t.begin_node("memory")?;
    t.property_string("device_type", "memory")?;
    t.property_array_u64("reg", &[config.image, parcel])?;
    t.end_node(node)?;

    let gic = &config.gic;
    let node = t.begin_node(&format!("interrupt-controller@{:x}", gic.dist))?;
    t.property_string("compatible", "arm,gic-v3")?;
    t.property_null("interrupt-controller")?;
    t.property_u32("#interrupt-cells", 3)?;
    t.property_u32("#address-cells", 0)?;
    t.property_array_u64("reg", &[gic.dist, Gic::DIST_BYTES, gic.redists, u64::from(gic.vcpus) * Gic::REDIST_BYTES])?;
    t.property_phandle(GIC)?;
    t.end_node(node)?;

    let cpus = t.begin_node("cpus")?;
    t.property_u32("#address-cells", 1)?;
    t.property_u32("#size-cells", 0)?;
    for i in 0..gic.vcpus {
        let node = t.begin_node(&format!("cpu@{i:x}"))?;
        t.property_string("device_type", "cpu")?;
        t.property_string("compatible", "arm,armv8")?;
        t.property_string("enable-method", "psci")?;
        t.property_u32("reg", i)?;
        t.end_node(node)?;
    }
    t.end_node(cpus)?;

    // Without this node the vCPUs have no PSCI.
    let node = t.begin_node("psci")?;
    t.property_string("compatible", "arm,psci-1.0")?;
    t.end_node(node)?;

    let vm = t.begin_node("gunyah-vm-config")?;
    t.property_string("image-name", "krun")?;
    t.property_string("vm-type", "aarch64-guest")?;
    t.property_string("os-type", "linux")?;
    t.property_array_u32("kernel-entry-offset", &[0, 0])?;

    let node = t.begin_node("memory")?;
    t.property_u32("#address-cells", 2)?;
    t.property_u32("#size-cells", 2)?;
    t.property_u64("base-address", config.image)?;
    t.property_u64("size-min", parcel)?;
    t.property_u64("size-max", parcel)?;
    t.end_node(node)?;

    let node = t.begin_node("interrupts")?;
    t.property_u32("config", GIC)?;
    t.end_node(node)?;

    let node = t.begin_node("vcpus")?;
    t.property_string("affinity", "proxy")?;
    t.property_string("config", "/cpus")?;
    t.property_u32("sched-timeslice", 5000)?;
    t.property_u32("sched-priority", u32::MAX)?;
    t.end_node(node)?;

    let devices = t.begin_node("vdevices")?;
    t.property_string("generate", "/hypervisor")?;
    let node = t.begin_node("shm-ram")?;
    t.property_string("vdevice-type", "shm")?;
    t.property_string("generate", "/hypervisor/shm-ram")?;
    t.property_null("peer-default")?;
    t.property_u64("dma_base", 0)?;
    let memory = t.begin_node("memory")?;
    t.property_u32("label", RAM_LABEL)?;
    t.property_u32("#address-cells", 2)?;
    t.property_u64("base", config.ram.start)?;
    t.end_node(memory)?;
    t.end_node(node)?;
    for irq in config.irqs.clone() {
        let name = format!("bell-{irq}");
        let node = t.begin_node(&name)?;
        t.property_string("vdevice-type", "doorbell")?;
        t.property_string("generate", &format!("/hypervisor/{name}"))?;
        t.property_u32("label", irq)?;
        t.property_null("peer-default")?;
        t.property_null("source-can-clear")?;
        t.property_array_u32("interrupts", &[SPI, irq - 32, EDGE_RISING])?;
        t.end_node(node)?;
    }
    t.end_node(devices)?;
    t.end_node(vm)?;
    t.end_node(root)?;
    t.finish()
}
