// SPDX-License-Identifier: BSD-2-Clause-Patent
// The user-space Mach message header and the two macros AudioControlNotification.h uses (XNU osfmk/mach/message.h).
#pragma once
#include <stdint.h>

typedef uint32_t mach_port_t;
typedef struct {
    uint32_t msgh_bits, msgh_size;
    mach_port_t msgh_remote_port, msgh_local_port, msgh_voucher_port;
    int32_t msgh_id;
} mach_msg_header_t;
#define MACH_MSG_TYPE_COPY_SEND 19
#define MACH_MSGH_BITS(remote, local) ((remote) | ((local) << 8))
