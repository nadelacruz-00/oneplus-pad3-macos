// SPDX-License-Identifier: BSD-2-Clause-Patent
// The numbers and layouts macOS 26C5035r's libsystem passes to kernel operations the open-source
// kernel leaves out. work_interval_instance_{start,update,finish} pass 0x60 bytes with operations
// 6, 7 and 8; work_interval_instance_alloc() and the setters store at the offsets below.
// kpersona_pidinfo_audit_token() is persona operation 10.
#include <stddef.h>
#include <stdint.h>

#include "abi.h"

_Static_assert(WORK_INTERVAL_OPERATION_START == 6, "start");
_Static_assert(WORK_INTERVAL_OPERATION_UPDATE == 7, "update");
_Static_assert(WORK_INTERVAL_OPERATION_FINISH == 8, "finish");
_Static_assert(offsetof(struct work_interval_instance_params, wiip_work_interval_id) == 0x00, "id");
_Static_assert(offsetof(struct work_interval_instance_params, wiip_instance_id) == 0x08, "instance");
_Static_assert(offsetof(struct work_interval_instance_params, wiip_start) == 0x10, "start");
_Static_assert(offsetof(struct work_interval_instance_params, wiip_finish) == 0x18, "finish");
_Static_assert(offsetof(struct work_interval_instance_params, wiip_deadline) == 0x20, "deadline");
_Static_assert(offsetof(struct work_interval_instance_params, wiip_complexity) == 0x28, "complexity");
_Static_assert(offsetof(struct work_interval_instance_params, wiip_create_flags) == 0x30, "flags");
_Static_assert(sizeof(struct work_interval_instance_params) <= 0x60, "within the bytes passed");
_Static_assert(PERSONA_OP_PIDINFO_AUDIT_TOKEN == 10, "persona info by audit token");

int
main(void)
{
	return 0;
}
