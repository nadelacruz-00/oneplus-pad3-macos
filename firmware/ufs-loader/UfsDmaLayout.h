// SPDX-License-Identifier: BSD-2-Clause-Patent
#pragma once
#include <Uefi.h>
#define UFS_UCD_BYTES 1024U
#define UFS_RESPONSE_OFFSET 64U
// UFSHCI Data Byte Count is an 18-bit, zero-based length per PRDT entry.
#define UFS_PRDT_MAX_DATA_BYTES (256U * 1024U)
#define UFS_MAX_TRANSFER_BYTES (4U * UFS_PRDT_MAX_DATA_BYTES)
EFI_STATUS UfsBuildNop(VOID *Utrd,UINTN UtrdBytes,VOID *Ucd,UINTN UcdBytes,UINT64 UcdIova,UINT8 Tag);
EFI_STATUS UfsCheckNop(CONST VOID *Utrd,CONST VOID *Ucd,UINT8 Tag);
// Startup power check: READ bCurrentPowerMode (IDN 2), available in any power mode.
// No arbitrary attribute or attribute-write constructor.
EFI_STATUS UfsBuildReadPowerMode(VOID *Utrd,UINTN UtrdBytes,VOID *Ucd,UINTN UcdBytes,UINT64 UcdIova,UINT8 Tag);
// Resume prerequisite only: START STOP UNIT Active on device WLUN D0,
// expected length zero, no PRDT and no DATA OUT. Not a block write interface.
EFI_STATUS UfsBuildResumeActive(VOID *Utrd,UINTN UtrdBytes,VOID *Ucd,UINTN UcdBytes,UINT64 UcdIova,UINT8 Tag);
typedef enum {UfsReadCapacity16,UfsReadLba10} UFS_READ_COMMAND;
EFI_STATUS UfsBuildReadCommand(VOID *Utrd,UINTN UtrdBytes,VOID *Ucd,UINTN UcdBytes,
                               UINT64 UcdIova,UINT64 DataIova,UINT32 DataBytes,
                               UINT8 Tag,UINT8 Lun,UFS_READ_COMMAND Command,UINT32 Lba,UINT16 Blocks);
// WRITE(10) with FUA set: the data is on the medium when the command completes.
EFI_STATUS UfsBuildWrite10(VOID *Utrd,UINTN UtrdBytes,VOID *Ucd,UINTN UcdBytes,
                           UINT64 UcdIova,UINT64 DataIova,UINT32 DataBytes,
                           UINT8 Tag,UINT8 Lun,UINT32 Lba,UINT16 Blocks);
EFI_STATUS UfsCheckReadResponse(CONST VOID *Trd,CONST VOID *Ucd,UINT8 Tag,UINT32 Requested,UINT32 *Transferred);
// Decode bounded fixed/descriptor sense. Invalid input sets available outputs to FF.
BOOLEAN UfsReadSense(CONST VOID *Ucd,UINT8 *Key,UINT8 *Asc,UINT8 *Ascq);
// Classify completed, identity-matched CHECK CONDITION replies with response 0 or 1.
// Bounded read callers and no-data SSU UNIT ATTENTION handling may reuse this.
// Callers restrict commands and retry counts; transport errors remain ineligible.
BOOLEAN UfsReadRetryable(CONST VOID *Trd,CONST VOID *Ucd,UINT8 Tag,UINT8 Lun,UINT32 Requested);
EFI_STATUS UfsParseCapacity(CONST VOID *Data,UINTN Bytes,UINT64 *LastLba,UINT32 *BlockBytes);
