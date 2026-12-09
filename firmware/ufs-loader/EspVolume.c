// SPDX-License-Identifier: BSD-2-Clause-Patent
#include "EspVolume.h"
#include "UfsGpt.h"
#include <Guid/Gpt.h>
#include <Library/BaseLib.h>
#include <Library/BaseMemoryLib.h>
#include <Library/HobLib.h>
#include <Library/MemoryAllocationLib.h>
#include <Library/PrintLib.h>
#include <Library/UefiBootServicesTableLib.h>
#include <Protocol/BlockIo.h>
#include <Protocol/DevicePath.h>
#include <Protocol/PartitionInfo.h>
#include <Protocol/SimpleFileSystem.h>
#include "BoardPartition.h"

extern EFI_GUID gSiliciumEntryArgHobGuid;

#pragma pack(1)
typedef struct {
    VENDOR_DEVICE_PATH Vendor;
    EFI_DEVICE_PATH_PROTOCOL End;
} UFS_WINDOW_PATH;
#pragma pack()

typedef struct {
    EFI_LBA First;
    EFI_LBA Last;
    BOOLEAN Found;
    BOOLEAN Invalid;
    EFI_HANDLE Handle;
    EFI_BLOCK_IO_MEDIA Media;
    EFI_BLOCK_IO_PROTOCOL Block;
    // The GPT entry the window was found by, so a consumer can confirm the partition by type and name.
    EFI_PARTITION_INFO_PROTOCOL Partition;
    UFS_WINDOW_PATH Path;
} UFS_WINDOW;

static UFS_WINDOW mWindows[2] = {
    {
        .Path = {
            { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof(VENDOR_DEVICE_PATH), 0 } },
              { 0x1cd99ec4, 0xdaa0, 0x4467, { 0xa6, 0x87, 0xb0, 0x05, 0xf4, 0xe4, 0xa3, 0x31 } } },
            { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof(EFI_DEVICE_PATH_PROTOCOL), 0 } }
        }
    },
    {
        .Path = {
            { { HARDWARE_DEVICE_PATH, HW_VENDOR_DP, { sizeof(VENDOR_DEVICE_PATH), 0 } },
              { 0x1cd99ec5, 0xdaa0, 0x4467, { 0xa6, 0x87, 0xb0, 0x05, 0xf4, 0xe4, 0xa3, 0x31 } } },
            { END_DEVICE_PATH_TYPE, END_ENTIRE_DEVICE_PATH_SUBTYPE, { sizeof(EFI_DEVICE_PATH_PROTOCOL), 0 } }
        }
    }
};

static EFI_STATUS EFIAPI ReadBlocks(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Bytes, VOID *Buffer)
{
    UFS_WINDOW *win = (This == &mWindows[0].Block) ? &mWindows[0] :
                      (This == &mWindows[1].Block) ? &mWindows[1] : NULL;
    if (!win || !Buffer) return EFI_INVALID_PARAMETER;
    if (!win->Media.MediaPresent) return EFI_NO_MEDIA;
    if (MediaId != win->Media.MediaId) return EFI_MEDIA_CHANGED;
    if (Bytes % win->Media.BlockSize) return EFI_BAD_BUFFER_SIZE;
    if (!Bytes) return EFI_SUCCESS;
    UINT64 blocks = Bytes / win->Media.BlockSize;
    if (Lba > win->Media.LastBlock || blocks - 1 > win->Media.LastBlock - Lba) return EFI_INVALID_PARAMETER;
    UINT8 *next = Buffer;
    while (blocks) {
        UINT16 count = (UINT16)MIN(blocks, UFS_DATA_BYTES / win->Media.BlockSize);
        EFI_STATUS status = UfsRead((UINT32)(win->First + Lba), count, next);
        if (EFI_ERROR(status)) return status;
        blocks -= count;
        Lba += count;
        next += count * win->Media.BlockSize;
    }
    return EFI_SUCCESS;
}
static EFI_STATUS EFIAPI WriteBlocks(EFI_BLOCK_IO_PROTOCOL *This, UINT32 MediaId, EFI_LBA Lba, UINTN Bytes, VOID *Buffer)
{
    return EFI_WRITE_PROTECTED;
}
static EFI_STATUS EFIAPI Flush(EFI_BLOCK_IO_PROTOCOL *This) { return EFI_SUCCESS; }
static EFI_STATUS EFIAPI Reset(EFI_BLOCK_IO_PROTOCOL *This, BOOLEAN Extended) { return EFI_SUCCESS; }

static VOID RecordMatch(UFS_WINDOW *Win, CONST EFI_PARTITION_ENTRY *Part)
{
    if (Win->Found || Part->EndingLBA < Part->StartingLBA || Part->EndingLBA > MAX_UINT32) {
        Win->Invalid = TRUE;
        return;
    }
    Win->First = Part->StartingLBA;
    Win->Last  = Part->EndingLBA;
    Win->Found = TRUE;
    CopyMem(&Win->Partition.Info.Gpt, Part, sizeof(Win->Partition.Info.Gpt));
}

static EFI_STATUS FindPartitions(UINT64 Last, UINT32 BlockBytes)
{
    mWindows[0].Found = mWindows[0].Invalid = FALSE;
    mWindows[1].Found = mWindows[1].Invalid = FALSE;
    UINT8 *sector = AllocatePool(BlockBytes);
    if (!sector) return EFI_OUT_OF_RESOURCES;
    UFS_GPT_HEADER header;
    EFI_STATUS status = UfsRead(1, 1, sector);
    if (!EFI_ERROR(status)) status = UfsGptParseHeader(sector, BlockBytes, Last, BlockBytes, &header);
    FreePool(sector);
    if (EFI_ERROR(status)) return status;
    UINTN blocks = (header.ArrayBytes + BlockBytes - 1) / BlockBytes;
    UINT8 *entries = AllocatePool(blocks * BlockBytes);
    if (!entries) return EFI_OUT_OF_RESOURCES;
    status = UfsRead((UINT32)header.EntryLba, (UINT16)blocks, entries);
    UINTN active;
    if (!EFI_ERROR(status)) status = UfsGptCheckEntries(entries, header.ArrayBytes, &header, &active);
    if (!EFI_ERROR(status)) {
        STATIC CONST EFI_GUID EspType = EFI_PART_TYPE_EFI_SYSTEM_PART_GUID;
        // Discoverable Partitions Specification Linux filesystem data GUID.
        STATIC CONST EFI_GUID LinuxDataType = {
            0x0fc63daf, 0x8483, 0x4772, { 0x8e, 0x79, 0x3d, 0x69, 0xd8, 0x47, 0x7d, 0xe4 }
        };
        STATIC CONST CHAR16 wantedEsp[] = UFS_ESP_NAME;
        STATIC CONST CHAR16 wantedLinux[] = UFS_LINUX_ROOTFS_NAME;
        for (UINTN i = 0; i < header.Entries; ++i) {
            EFI_PARTITION_ENTRY *part = (VOID *)(entries + i * header.EntryBytes);
            if (CompareGuid(&part->PartitionTypeGUID, &EspType) &&
                sizeof(wantedEsp) <= sizeof(part->PartitionName) &&
                !CompareMem(part->PartitionName, wantedEsp, sizeof(wantedEsp))) {
                RecordMatch(&mWindows[0], part);
            } else if (CompareGuid(&part->PartitionTypeGUID, &LinuxDataType) &&
                       sizeof(wantedLinux) <= sizeof(part->PartitionName) &&
                       !CompareMem(part->PartitionName, wantedLinux, sizeof(wantedLinux))) {
                RecordMatch(&mWindows[1], part);
            }
        }
        if (mWindows[0].Invalid) {
            status = EFI_COMPROMISED_DATA;
        } else if (!mWindows[0].Found) {
            status = EFI_NOT_FOUND;
        }
    }
    FreePool(entries);
    return status;
}

static EFI_STATUS PublishWindow(UFS_WINDOW *Win, UINT32 MediaId, UINT8 IsSystem, UINT32 BlockBytes, EFI_HANDLE *Handle)
{
    Win->Media.MediaId = MediaId;
    Win->Media.MediaPresent = TRUE;
    Win->Media.LogicalPartition = TRUE;
    Win->Media.ReadOnly = TRUE;
    Win->Media.BlockSize = BlockBytes;
    Win->Media.LastBlock = Win->Last - Win->First;
    Win->Block = (EFI_BLOCK_IO_PROTOCOL){EFI_BLOCK_IO_PROTOCOL_REVISION, &Win->Media, Reset, ReadBlocks, WriteBlocks, Flush};
    Win->Partition.Revision = EFI_PARTITION_INFO_PROTOCOL_REVISION;
    Win->Partition.Type = PARTITION_TYPE_GPT;
    Win->Partition.System = IsSystem;
    return gBS->InstallMultipleProtocolInterfaces(Handle, &gEfiBlockIoProtocolGuid, &Win->Block,
        &gEfiDevicePathProtocolGuid, &Win->Path, &gEfiPartitionInfoProtocolGuid, &Win->Partition, NULL);
}

EFI_STATUS UfsOpenEsp(struct mailbox *box, ESP_VOLUME *volume)
{
    UINT64 last;
    SetMem(volume, sizeof(*volume), 0);
    volume->FsStatus = EFI_NOT_STARTED;
    EFI_STATUS status = UfsStart(box, &last, &volume->BlockBytes);
    volume->Stage = UfsStage();
    if (EFI_ERROR(status)) return status;
    volume->Stage = "GPT";
    checkpoint(box, "UFS GPT\n");
    status = FindPartitions(last, volume->BlockBytes);
    if (EFI_ERROR(status)) return status;
    volume->First = mWindows[0].First;
    volume->Last = mWindows[0].Last;
    volume->Stage = "ESP window";
    status = PublishWindow(&mWindows[0], 1, 1, volume->BlockBytes, &volume->Handle);
    if (EFI_ERROR(status)) return status;
    mWindows[0].Handle = volume->Handle;
    if (mWindows[1].Found && !mWindows[1].Invalid) {
        mWindows[1].Handle = NULL;
        if (!EFI_ERROR(PublishWindow(&mWindows[1], 2, 0, volume->BlockBytes, &mWindows[1].Handle))) {
            checkpoint(box, "Linux rootfs window\n");
        }
    }
    gBS->ConnectController(volume->Handle, NULL, NULL, TRUE);
    EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *fs;
    volume->FsStatus = gBS->HandleProtocol(volume->Handle, &gEfiSimpleFileSystemProtocolGuid, (VOID **)&fs);
    if (!EFI_ERROR(volume->FsStatus))
        volume->FsStatus = fs->OpenVolume(fs, &volume->Root);
    return EFI_SUCCESS;
}

EFI_STATUS UfsCloseEsp(struct mailbox *box, ESP_VOLUME *volume)
{
    EFI_STATUS status = EFI_SUCCESS;
    if (volume->Root) {
        checkpoint(box, "ESP root closing\n");
        status = volume->Root->Close(volume->Root);
        checkpoint(box, "ESP root closed\n");
    }
    // Read-only volumes remain bound until ExitBootServices. Stop only the hardware we own.
    mWindows[0].Media.MediaPresent = FALSE;
    mWindows[1].Media.MediaPresent = FALSE;
    EFI_STATUS stopped = UfsStop(box);
    return EFI_ERROR(status) ? status : stopped;
}

VOID UfsRecord(struct mailbox *Box, CONST CHAR8 *Text)
{
    // Repeat both polarities in independent slots; each corresponding bit is a vote.
    // The console ring includes the replicas so Linux can archive them after reset.
    UINT8 record[128] = {0};
    UINT32 crc;
    AsciiSPrint((CHAR8 *)record, sizeof(record)-4, "%a", Text);
    crc = UfsGptCrc32(record, sizeof(record)-4);
    CopyMem(record+sizeof(record)-4, &crc, 4);
    volatile UINT8 *data = (volatile UINT8 *)(UINTN)(Box->base + 12);
    for (UINTN i = 0; i < 17; ++i) {
        UINTN pos = 4096 + 512*i;
        for (UINTN j = 0; j < sizeof(record); ++j) {
            data[pos+j] = record[j];
            data[pos+sizeof(record)+j] = ~record[j];
        }
        for (UINTN j=0; j<2*sizeof(record); j+=32) clean(data+pos+j);
    }
    __asm__ volatile("dsb sy" ::: "memory");
    Box->written = 4096 + 16*512 + 2*sizeof(record);
    checkpoint(Box, Text);
}
