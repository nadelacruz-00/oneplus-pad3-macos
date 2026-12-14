/* SPDX-License-Identifier: BSD-2-Clause-Patent
 * Copyright (c) 2026 Leo Zhang. */
#ifndef SM8750_AUDIO_CONTROL_NOTIFICATION_H
#define SM8750_AUDIO_CONTROL_NOTIFICATION_H
#include <mach/message.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

/* IOAudio2 type-0 port: counted 32-byte records, not property addresses.
 * For cval the union payload starts with the applied SInt32 raw value. */
typedef struct {
    uint32_t controlID;
    uint32_t event;
    int32_t value;
    uint32_t reserved[5];
} Sm8750Audio2ControlNotification;

typedef struct {
    mach_msg_header_t header;
    uint32_t reserved;
    uint32_t count;
    Sm8750Audio2ControlNotification entry;
} Sm8750Audio2NotificationMessage;

#ifdef __cplusplus
#define SM8750_AUDIO_ABI_ASSERT static_assert
#else
#define SM8750_AUDIO_ABI_ASSERT _Static_assert
#endif
/* XNU's internal ports are pointers: its 32-byte header is deflated to the
 * 24-byte user header on copyout. Keep the 40-byte body intact in both ABIs. */
#ifdef KERNEL
SM8750_AUDIO_ABI_ASSERT(sizeof(mach_msg_header_t) == 32, "kernel Mach header ABI");
#else
SM8750_AUDIO_ABI_ASSERT(sizeof(mach_msg_header_t) == 24, "user Mach header ABI");
#endif
SM8750_AUDIO_ABI_ASSERT(sizeof(Sm8750Audio2ControlNotification) == 32, "IOAudio2 record ABI");
SM8750_AUDIO_ABI_ASSERT(sizeof(Sm8750Audio2NotificationMessage) == sizeof(mach_msg_header_t) + 40, "IOAudio2 native message ABI");
SM8750_AUDIO_ABI_ASSERT(offsetof(Sm8750Audio2NotificationMessage, count) == sizeof(mach_msg_header_t) + 4, "IOAudio2 count offset");
SM8750_AUDIO_ABI_ASSERT(offsetof(Sm8750Audio2NotificationMessage, entry) == sizeof(mach_msg_header_t) + 8, "IOAudio2 entries offset");
SM8750_AUDIO_ABI_ASSERT(offsetof(Sm8750Audio2ControlNotification, controlID) == 0, "IOAudio2 UCID offset");
SM8750_AUDIO_ABI_ASSERT(offsetof(Sm8750Audio2ControlNotification, event) == 4, "IOAudio2 event offset");
SM8750_AUDIO_ABI_ASSERT(offsetof(Sm8750Audio2ControlNotification, value) == 8, "IOAudio2 value offset");
SM8750_AUDIO_ABI_ASSERT(sizeof(Sm8750Audio2NotificationMessage) - sizeof(mach_msg_header_t) + 24 == 64,
                       "IOAudio2 user wire message ABI");
#undef SM8750_AUDIO_ABI_ASSERT

static inline void sm8750_audio_control_notification(Sm8750Audio2NotificationMessage *message,
                                                    mach_port_t port, uint32_t controlID, uint32_t applied)
{
    memset(message, 0, sizeof *message);
    message->header.msgh_bits = MACH_MSGH_BITS(MACH_MSG_TYPE_COPY_SEND, 0);
    message->header.msgh_size = sizeof *message;
    message->header.msgh_remote_port = port;
    message->count = 1;
    message->entry.controlID = controlID;
    message->entry.event = 0x6376616cU; /* cval */
    message->entry.value = (int32_t)applied;
}
#endif
