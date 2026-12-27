#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Every isochronous transfer the controller completes reaches its client: the linked collection's own xHCI code, Sm8750XhciHost's
overrides included, takes transfer events from interrupter 0 for an OUT ring and a feedback IN ring.

  isochronous_completion.py KERNEL_COLLECTION

The code of AppleUSBXHCI runs in Unicorn (pip install unicorn). The kernel's locks and clock, the class casts and the hand-over
of a finished request to its client are answered here. The field offsets are those of the 26C91 classes."""
import json
import struct
import sys
import unittest
from pathlib import Path

from unicorn import UC_ARCH_ARM64, UC_HOOK_CODE, UC_MODE_ARM, Uc
from unicorn.arm64_const import UC_ARM64_REG_LR, UC_ARM64_REG_PC, UC_ARM64_REG_SP, UC_ARM64_REG_X0, UC_CPU_ARM64_MAX

sys.path.insert(0, str(Path(__file__).resolve().parents[5] / 'tools/build-support/kc'))
from fileset_kc import Kernelcache  # noqa: E402

PRIMARY_INTERRUPT, MANUALLY_PROCESS_INTERRUPTS = 0xc58, 0xc68
HOST, DEVICE = '__ZTV14Sm8750XhciHost', '__ZTV18AppleUSBXHCIDevice'
ENDPOINT, RING, REQUEST = ('__ZTV31AppleUSBXHCIIsochronousEndpoint', '__ZTV35AppleUSBXHCIIsochronousTransferRing',
                           '__ZTV30AppleUSBXHCIIsochronousRequest')
STATE, REGISTERS, DEVICES, INTERRUPTER, RINGS, LAST_RING = 0x2b0, 0x658, 0x6b0, 0xeb8, 0xf68, 0xf70
HEAP, STACK, RETURN = 0xfffffe2000000000, 0xfffffe3000000000, 0xfffffe4000000000
SLOT, OUT, FEEDBACK = 1, 2, 3
ISOCHRONOUS_TRB, LINK_TRB, TRANSFER_EVENT, SUCCESS = 5 << 10, 6 << 10, 32 << 10, 1 << 24


def load(path):
    collection = Kernelcache(path.read_bytes())
    symbols = json.loads(path.with_suffix('.natives.json').read_text())
    for bundle in ('com.apple.driver.usb.AppleUSBXHCI', 'com.apple.driver.usb.AppleUSBCommon', 'com.apple.kernel'):
        for name, _kind, _section, _description, value in collection.symbols(collection.macho(bundle)):
            if value:
                symbols.setdefault(name, value)
    image = bytearray(collection.data)
    for site, _raw, target, *_ in collection.chained_sites():
        struct.pack_into('<Q', image, collection.file_offset(site, 8), target)
    return collection, symbols, image


class Machine:
    def __init__(self, collection, symbols, image):
        self.collection, self.symbols, self.image = collection, symbols, image
        self.uc = Uc(UC_ARCH_ARM64, UC_MODE_ARM)
        self.uc.ctl_set_cpu_model(UC_CPU_ARM64_MAX)
        segments = [s for s in collection.segments if s['size'] and s['name'] != '__LINKEDIT']
        low, high = min(s['va'] for s in segments), max(s['va'] + s['size'] for s in segments)
        self.uc.mem_map(low, high - low + 0x3fff & ~0x3fff)
        for s in segments:
            self.uc.mem_write(s['va'], bytes(image[s['fileoff']:s['fileoff'] + s['filesize']]))
        for region in (HEAP, STACK, RETURN):
            self.uc.mem_map(region, 0x100000)
        self.uc.mem_write(RETURN, bytes.fromhex('c0035fd6') * 0x100)    # ret
        self.next, self.answers, self.events, self.delivered = HEAP, {}, [], []
        self.locked, self.interrupts, self.clock = 0, 1, 1000
        self.uc.hook_add(UC_HOOK_CODE, self.step)
        self.answer(symbols['_IOSimpleLockLock'], lambda _: self.lock(1))
        self.answer(symbols['_IOSimpleLockUnlock'], lambda _: self.lock(0))
        self.answer(symbols['_ml_set_interrupts_enabled'], self.set_interrupts)
        self.answer(symbols['_ml_get_interrupts_enabled'], lambda _: self.interrupts)
        self.answer(symbols['_ml_at_interrupt_context'], lambda _: 0)
        self.answer(symbols['_mach_absolute_time'], self.time)
        self.answer(symbols['__ZNK9IOService10isInactiveEv'], lambda _: 0)
        self.answer(symbols['__ZN15OSMetaClassBase12safeMetaCastEPKS_PK11OSMetaClass'], lambda x0: x0)
        self.answer(symbols['__ZN24AppleUSBRequestCompleter20completeRequestChainEP15AppleUSBRequest'], self.deliver)
        self.answer(self.slot(REQUEST, 0x248), lambda _: 0)             # checkpoint: a signpost
        self.answer(self.slot(REQUEST, 0x2c0), lambda _: 0)             # finish: gives the request's descriptors back
        self.transactions = {}
        self.answer(self.slot(REQUEST, 0x1b0), self.transactions.get)

    def step(self, uc, pc, _size, _data):
        if answer := self.answers.get(pc):
            uc.reg_write(UC_ARM64_REG_X0, answer(uc.reg_read(UC_ARM64_REG_X0)) or 0)
            uc.reg_write(UC_ARM64_REG_PC, uc.reg_read(UC_ARM64_REG_LR))

    def answer(self, address, function):
        self.answers[address] = function

    def lock(self, taken):
        assert self.locked != taken and not self.interrupts, 'a spin lock taken twice, or with interrupts on'
        self.locked = taken

    def set_interrupts(self, enabled):
        before, self.interrupts = self.interrupts, enabled & 1
        return before

    def time(self, _):
        self.clock += 1
        return self.clock

    def deliver(self, request):
        assert not self.locked and self.interrupts, 'the completer sleeps on a lock'
        self.delivered.append(request)

    def slot(self, vtable, offset):
        return struct.unpack_from('<Q', self.image, self.collection.file_offset(self.symbols[vtable] + 16 + offset, 8))[0]

    def write(self, address, form, *values):
        self.uc.mem_write(address, struct.pack('<' + form, *values))

    def read(self, address):
        return struct.unpack('<Q', self.uc.mem_read(address, 8))[0]

    def new(self, vtable=None):
        address, self.next = self.next, self.next + 0x1000
        if vtable:
            self.write(address, 'Q', self.symbols[vtable] + 16)
        return address

    def call(self, function, *arguments):
        for i, value in enumerate(arguments):
            self.uc.reg_write(UC_ARM64_REG_X0 + i, value)
        self.uc.reg_write(UC_ARM64_REG_SP, STACK + 0x80000)
        self.uc.reg_write(UC_ARM64_REG_LR, RETURN)
        self.uc.emu_start(function, RETURN, count=1000000)
        assert self.uc.reg_read(UC_ARM64_REG_PC) == RETURN, 'the handler did not return'


class Controller(Machine):
    def __init__(self, *collection):
        super().__init__(*collection)
        self.host, self.device, interrupter, methods = self.new(HOST), self.new(DEVICE), self.new(), self.new()
        self.write(self.host + STATE, 'I', 1)
        self.write(self.host + REGISTERS, 'Q', self.new())
        self.write(self.host + DEVICES + (SLOT << 4 | 8), 'Q', self.device)
        self.write(self.host + INTERRUPTER, 'Q', interrupter)
        self.write(self.host + LAST_RING, 'Q', self.host + RINGS)
        self.write(interrupter, 'Q', methods)
        next_event, acknowledge = RETURN + 0x100, RETURN + 0x200
        self.write(methods + 0x158, 'Q', next_event)
        self.write(methods + 0x180, 'Q', acknowledge)
        self.answer(next_event, lambda _: self.events.pop(0) if self.events else 0)
        self.answer(acknowledge, lambda _: 0)

    def stream(self, endpoint, count):
        """A registered isochronous ring and its COUNT queued requests of one transfer: (request, bus address, transaction)."""
        pipe, ring, queued = self.new(ENDPOINT), self.new(RING), []
        self.write(self.device + 0x58 + 8 * endpoint, 'Q', pipe)
        self.write(pipe + 0x40, 'Q', ring)
        self.write(ring + 0x28, 'Q', pipe)
        self.write(ring + 0x78, 'Q', self.new())
        self.write(self.read(self.host + LAST_RING), 'Q', ring)
        self.write(self.host + LAST_RING, 'Q', ring + 0x10)
        tail = ring + 0x40
        for i in range(count):
            request, trbs, descriptor, transaction = self.new(REQUEST), self.new(), self.new(), self.new()
            bus = 0x880000000 | endpoint << 16 | i << 8
            self.write(trbs, '8I', 0, 0, 96, ISOCHRONOUS_TRB, 0, 0, 0, LINK_TRB)
            self.write(descriptor, 'QQQQ', trbs, 1, bus, 0)
            self.write(request + 0x2c0, 'QQQ', descriptor, descriptor, descriptor)
            self.write(tail, 'Q', request)
            tail = request + 0x288
            self.transactions[request] = transaction
            queued.append((request, bus, transaction))
        self.write(ring + 0x48, 'Q', tail)
        return ring, queued

    def complete(self, endpoint, bus):
        event = self.new()
        self.write(event, 'QII', bus, SUCCESS, SLOT << 24 | endpoint << 16 | TRANSFER_EVENT)
        self.events.append(event)


class IsochronousCompletion(unittest.TestCase):
    def completions(self, handler):
        controller = Controller(*COLLECTION)
        play, sent = controller.stream(OUT, 4)
        feedback, received = controller.stream(FEEDBACK, 2)
        done = [(OUT, sent[0]), (OUT, sent[1]), (FEEDBACK, received[0]), (OUT, sent[2])]
        for endpoint, (_request, bus, _transaction) in done:
            controller.complete(endpoint, bus)
        controller.call(controller.slot(HOST, handler), controller.host, 0, 1)
        self.assertEqual(sorted(controller.delivered), sorted(request for _, (request, _, _) in done))
        self.assertEqual([r for r in controller.delivered if r != received[0][0]], [r for r, _, _ in sent[:3]])
        self.assertEqual((controller.read(play + 0x40), controller.read(feedback + 0x40)), (sent[3][0], received[1][0]))
        for _, (_request, _bus, transaction) in done:
            self.assertGreater(controller.read(transaction + 0x10), 1000, 'no completion time for the client\'s clock')

    def test_interrupt(self):
        self.completions(PRIMARY_INTERRUPT)

    def test_last_sweep_before_a_stopped_endpoint_aborts_its_requests(self):
        self.completions(MANUALLY_PROCESS_INTERRUPTS)


if __name__ == '__main__':
    COLLECTION = load(Path(sys.argv.pop(1)))
    unittest.main()
