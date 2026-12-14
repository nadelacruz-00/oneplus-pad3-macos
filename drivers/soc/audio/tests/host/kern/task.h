// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <IOKit/IOUserClient.h>

inline int task_get_platform_binary(task_t task) { return task->platform; }
