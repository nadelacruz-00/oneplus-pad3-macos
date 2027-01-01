// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <stdint.h>
#include <stddef.h>
class IOService;
namespace erhaiuart {
bool setupPins(IOService *owner);
bool detected();
void armDetect();
void disarmDetect();
void parkDetect(bool wakes);
bool consumeDetectIrq();
unsigned detectIrqCount();
void armHall();
void disarmHall();
bool consumeHallIrq();
unsigned hallIrqCount();
int hallOpen();
bool start(IOService *owner);
void power(bool enabled);
bool stop();
void publishDma(IOService *owner);
unsigned read(uint8_t *out,unsigned capacity);
unsigned rxDrops();
struct RxIrqObservation {
    unsigned statusBits, errorBits, errorReads, overrunReads;
};
RxIrqObservation rxIrqs();
bool send(const uint8_t *bytes,unsigned size,void (*drainRx)());
uint64_t milliseconds();
unsigned generation();
void notify();
void wait(unsigned observed,unsigned timeoutMs);
unsigned irqCount();
}
