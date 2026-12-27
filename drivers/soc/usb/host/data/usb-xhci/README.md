# The AppleUSBXHCI ABI of one kernel collection (data only)

`abi-26C91-mac17j.json` is what `Sm8750XhciHost` (`package/Sm8750XhciHost`, path **A2** of `docs/drivers/usb-host.md` §5) needs in
order to be a direct subclass of the generic Apple xHCI driver of **one** kernel collection: the class's 427 virtual slots with the
PAC diversity and the symbol each slot must reach, the instance size `0xf88`, synthetic declarations for the private slots, the
four private slots the subclass implements and the offset of the one field it writes. It holds **numbers and names only**: no Apple code, no
Apple bytes.
Nothing generated from it is committed either — the declaration header `OriginalUsbXhciABI.h` is a build output under
`out/native-kexts/Sm8750XhciHost/`.

| Field | Value |
|---|---|
| Class / fileset | `AppleUSBXHCI` / `com.apple.driver.usb.AppleUSBXHCI` 1.2 |
| Kernel collection | macOS **27.3.1** build **26C91**, `kernelcache.release.mac17j` (decompressed) |
| Collection SHA-256 | `0c825660283362c6cfaf03a042f4d3e819d1c83d75b9d8fef980db0965157b87` |
| Slots / instance size | 427 / `0xf88`; IOService prefix 272 slots; no pure virtual slot |
| Drain word | `0xf40` in the instance (`isochronous_work`), see "Every transfer event on interrupter 0" |
| Overridden slots | **292** desired power state (`XHCI_DESIRED_POWER`, diversity `0x4c77`), **395** primary interrupt (`XHCI_PRIMARY_INTERRUPT`, `0x4133`), **419** 64-bit register read (`XHCI_READ64`, `0xe26f`), **421** 64-bit register write (`XHCI_WRITE64`, `0x6089`) |

## Provenance

The slot roles, the synthetic declaration names and the original bindings come from the reviewed fixture
`scripts/usb-xhci-26C5035r.json` of **UniXNU-sheng** (`unixnu-research/UniXNU-sheng`, `main`
`00ba90984e831e4c6ce30ec3d8a56e6434e9f1af`, SHA-256 `c6d7ad3855b213b794b11f5a6efc4922cc957cf6285e000ad69dac7ab661946b`,
BSD-2-Clause-Patent). That fixture pins the 27.3 beta collection (26C5035r) the data was first made for.

Everything in this file was then **re-derived from the 26C91 collection** and compared with that fixture: all 427 slot targets (as symbol names), all 427 PAC
diversities, the signing key (IA) and address diversification of every entry, and the instance size the class's `OSMetaClass`
constructor passes are the same in both builds; only the addresses moved. `tooling/k27/xhci-abi.py check-kc` repeats the read at
every build. The `slots` column with the symbol names is ours, from that read.

## How it is used, and what refuses a change

- `tooling/k27/xhci-abi.py header --out DIR` generates `OriginalUsbXhciABI.h` at build time (`build-native-sm8750-xhcihost.sh`).
- `xhci-abi.py check-kc KC` refuses a collection whose SHA-256, vtable, instance size or drain word is not the recorded one. The build runs it
  against `KC_BASE` **before** compiling, so a new macOS seed stops the A2 build instead of producing a collection that links and
  then traps (the collection builder's own vtable check compares inherited targets only: not diversities, not the slot count, not
  the instance size).
- `xhci-abi.py check-object OBJECT.o` refuses a compiled subclass whose vtable is not exactly the original's 427 slots, whose
  entries are not IA + address-diversified with the original diversities, or which implements any slot other than 260, 292, 395, 419 and
  421.
- `xhci-abi.py self-test` (also run by the build) proves on synthetic objects that those gates refuse a changed diversity, an added
  virtual method, a stolen slot, a missing slot, another signing key, an unsigned pointer, a foreign binding, and a changed
  collection.

## Every transfer event on interrupter 0

SM8750's DWC_usb31 reports 3 interrupters, but only interrupter 0 has a wire to the GIC (SPI 133; `sm8750.dtsi` gives the core no
other xHCI line). `AppleUSBXHCIRequest::prepare`, `AppleUSBXHCISparseRequest::prepare` and
`AppleUSBXHCIIsochronousRequest::prepare` write interrupter 1 (control, bulk, interrupt, streams) and 2 (isochronous) into every TRB
as literals, so their completion events land on rings nothing signals and advance only through the transfer timeout. Linux targets
every TRB at interrupter 0, and Apple's primary handler dispatches a transfer event as the secondary ones do.

`xhci-abi.py route-ir0 KC OUT` (run by `tools/build-support/collection.py` before the link) copies the pinned collection with those
literals set to 0. It finds them by instruction pattern in the three functions (`MOVZ`/`MOVK #1<<6|#2<<6, LSL #16` and
`ORR #1<<22|#1<<23` for dword 2 bits 31:22; the literal `w3` of every `addTD` call, located through `AppleUSBXHCIRequest`'s vtable
entry for `addTD`). `interrupter_routing` records how many of each the 26C91 build has per function and the SHA-256 of
`AppleUSBXHCI`'s `__TEXT_EXEC` after the change; any other collection, count or result is refused.

For an isochronous transfer (sound cards, cameras, capture devices) that dispatch only marks the request complete. `scavengeRequests`
hands completed requests to their clients, and `isochronousInterrupt` calls it for every isochronous ring while bit 0 of the drain
word is set. The interrupt filter of interrupter 2 sets that bit; the primary handler does not, so a stream would stop once every
queued request had run. `Sm8750XhciHost` therefore overrides the primary handler: the original, then the bit, then
`isochronousInterrupt`. The same override covers `manuallyProcessInterrupts`, with which `AppleUSBXHCIEndpoint::stop` collects the
last completions before the remaining requests are aborted.

Why there: `primaryInterrupt` runs with the controller's work-loop gate closed, as `isochronousInterrupt` does on a Mac, and closing a
pipe takes that gate too, so no ring goes away while it is drained. The drain takes finished requests off the ring under the ring's
spin lock and, after releasing it, queues them on their `AppleUSBRequestCompleter`; no client code runs inside it. Queuing takes a
mutex, so it cannot move into an interrupt filter. An event without a filter timestamp gets the time at which it is handled.
`tests/isochronous_completion.py` runs this path in the linked collection.

**Never carry the slot numbers to another collection.** A new seed or a new macOS build needs a fixture rebuilt for it; the gate
exists to make that failure loud.
