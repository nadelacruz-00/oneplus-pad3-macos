// SPDX-License-Identifier: BSD-2-Clause-Patent
// Host ASan+UBSan tests for RootLayout.h: where NativeUfs publishes the root from. The root is the system disk whose store fills
// the one Apple APFS partition named "macos" on LUN 0; that partition is also the only range NativeUfs writes. The GPT fixtures
// use the tablet's LUN 0 geometry and an independent CRC32 and GUID encoder.
#include <cassert>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <map>
#include <strings.h>
#include <vector>

#include "Erhai.h"
#include "RootDiagnostics.h"

namespace {
// The kernel types and services RootLayout.h uses (RootCommands.h and NativeUfs.cpp provide them in the driver).
using IOReturn = int;
constexpr IOReturn kIOReturnSuccess = 0, kIOReturnIOError = 1;
struct PartitionRange { uint64_t first, last; };
UfsRootDiagnostics gRootDiagnostic;
unsigned gLogLines;
void IOLog (const char *, ...) { ++gLogLines; }
void rootStage (const char *stage) { gRootDiagnostic.stage = stage; }

struct Read { uint8_t lun; uint64_t lba; uint32_t blocks; };
std::map<uint64_t, std::vector<uint8_t>> gBlocks;
std::vector<Read> gReads;
uint64_t gFailLba = UINT64_MAX;

IOReturn hostRead4k (uint8_t lun, uint64_t lba, uint32_t blocks, void *dst)
{
  gReads.push_back ({lun, lba, blocks});
  if (lba <= gFailLba && gFailLba < lba + blocks) return kIOReturnIOError;
  for (uint32_t i = 0; i < blocks; ++i) {
    auto block = gBlocks.find (lba + i);
    uint8_t *at = static_cast<uint8_t *> (dst) + i * 4096;
    if (block == gBlocks.end ()) memset (at, 0, 4096);
    else memcpy (at, block->second.data (), 4096);
  }
  return kIOReturnSuccess;
}

#include "../../../../boot/guard/boot_guard.h"
#include "RootLayout.h"

uint32_t crc32 (const uint8_t *data, size_t bytes)
{
  static uint32_t table[256];
  if (!table[1])
    for (uint32_t n = 0; n < 256; ++n) {
      uint32_t c = n;
      for (int k = 0; k < 8; ++k) c = c & 1 ? 0xedb88320U ^ (c >> 1) : c >> 1;
      table[n] = c;
    }
  uint32_t crc = 0xffffffffU;
  for (size_t i = 0; i < bytes; ++i) crc = table[(crc ^ data[i]) & 0xff] ^ (crc >> 8);
  return ~crc;
}

void put32 (uint8_t *at, uint32_t v) { for (int i = 0; i < 4; ++i) at[i] = uint8_t (v >> (8 * i)); }
void put64 (uint8_t *at, uint64_t v) { for (int i = 0; i < 8; ++i) at[i] = uint8_t (v >> (8 * i)); }

// A GUID string in GPT's mixed-endian byte order.
void putGuid (uint8_t *at, const char *text)
{
  unsigned v[16];
  sscanf (text, "%2x%2x%2x%2x-%2x%2x-%2x%2x-%2x%2x-%2x%2x%2x%2x%2x%2x", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6],
          &v[7], &v[8], &v[9], &v[10], &v[11], &v[12], &v[13], &v[14], &v[15]);
  static const int order[16] = {3, 2, 1, 0, 5, 4, 7, 6, 8, 9, 10, 11, 12, 13, 14, 15};
  for (int i = 0; i < 16; ++i) at[i] = uint8_t (v[order[i]]);
}

constexpr const char *kApfs = "7C3457EF-0000-11AA-AA11-00306543ECAC";
constexpr const char *kLinux = "0FC63DAF-8483-4772-8E79-3D69D8477DE4";
constexpr const char *kEsp = "C12A7328-F81F-11D2-BA4B-00A0C93EC93B";
constexpr const char *kNvram = BOOT_GUARD_PART_TYPE;
constexpr const char *kUnused = "00000000-0000-0000-0000-000000000000";

struct Part { const char *type; uint64_t first, last; const char *name; };

// The tablet's LUN 0 (boards/erhai/board.toml): 124196864 sectors of 4096 bytes, entries at LBA 2..5, last usable LBA 124196858.
struct Gpt {
  uint64_t backup = 124196863, firstUsable = 6, lastUsable = 124196858, entriesLba = 2;
  uint32_t count = 128, revision = 0x00010000;
  std::vector<Part> parts = {{kLinux, 6, 3617585, "android"},
                             {kLinux, 3617586, 56046385, "userdata"},
                             {kLinux, 56047616, 71776255, "linux_rootfs"},
                             {kLinux, 71776256, 97990655, "linux_data"},
                             {kEsp, 97990656, 98252799, "macos_esp"},
                             {kNvram, 98252800, 98254847, "macos_nvram"},
                             {kApfs, 98254848, 124196858, "macos"}};
  size_t lastSlot = 0;  // when set, the last partition's entry index
  bool breakHeaderCrc = false, breakEntriesCrc = false;

  void write () const
  {
    gBlocks.clear ();
    gReads.clear ();
    // At least the largest table the parser accepts; the CRC covers the declared count.
    std::vector<uint8_t> entries (size_t (count > 128 ? count + 31 : 128) / 32 * 32 * 128);
    for (size_t i = 0; i < parts.size (); ++i) {
      uint8_t *e = entries.data () + (lastSlot && i + 1 == parts.size () ? lastSlot : i) * 128;
      putGuid (e, parts[i].type);
      put64 (e + 16, 0x1000 + i);
      put64 (e + 32, parts[i].first);
      put64 (e + 40, parts[i].last);
      for (size_t c = 0; parts[i].name[c]; ++c) e[56 + 2 * c] = uint8_t (parts[i].name[c]);
    }
    std::vector<uint8_t> header (4096);
    memcpy (header.data (), "EFI PART", 8);
    put32 (&header[8], revision);
    put32 (&header[12], 92);
    put64 (&header[24], 1);
    put64 (&header[32], backup);
    put64 (&header[40], firstUsable);
    put64 (&header[48], lastUsable);
    put64 (&header[72], entriesLba);
    put32 (&header[80], count);
    put32 (&header[84], 128);
    put32 (&header[88], crc32 (entries.data (), size_t (count) * 128) ^ breakEntriesCrc);
    put32 (&header[16], crc32 (header.data (), 92) ^ breakHeaderCrc);
    gBlocks[1] = header;
    for (size_t b = 0; b < entries.size () / 4096; ++b)
      gBlocks[entriesLba + b].assign (entries.begin () + b * 4096, entries.begin () + (b + 1) * 4096);
  }
};

struct Found { bool ok; const char *why; StoreLayout layout; };

Found find (const Gpt &gpt)
{
  gpt.write ();
  gRootDiagnostic = {};
  Found found {false, "", {}};
  found.ok = findStoreLayout (&found.layout, &found.why);
  return found;
}

bool refused (const Gpt &gpt, const char *why)
{
  Found found = find (gpt);
  return !found.ok && !strcmp (found.why, why) && !gRootDiagnostic.first;
}

void testTabletLayout ()
{
  Gpt gpt;
  const unsigned lines = gLogLines;
  Found found = find (gpt);
  assert (found.ok);
  assert (gLogLines - lines == gpt.parts.size ());  // one console line per used entry
  assert (found.layout.macos.first == 98254848 && found.layout.macos.last == 124196858);
  assert (found.layout.nvram.first == 98252800 && found.layout.nvram.last == 98254847);
  assert (gRootDiagnostic.first == 98254848 && gRootDiagnostic.last == 124196858);
  // The persistent store compares these GPT facts before and after it writes.
  assert (found.layout.gptEntriesLba == 2 && found.layout.gptEntryCount == 128);
  assert (found.layout.gptHeaderCrc == le32 (gBlocks[1].data () + 16));
  assert (found.layout.gptEntriesCrc == le32 (gBlocks[1].data () + 88));
  // One header read and one read of the four entry blocks, all on LUN 0: the parser fits the driver's scratch.
  assert (gReads.size () == 2);
  assert (gReads[0].lun == 0 && gReads[0].lba == 1 && gReads[0].blocks == 1);
  assert (gReads[1].lun == 0 && gReads[1].lba == 2 && gReads[1].blocks == 4);
  assert (!strcmp (gRootDiagnostic.stage, "GPT entries"));
  // An Android and macOS layout: the partition may start anywhere in the usable range.
  gpt.parts = {{kLinux, 6, 3617585, "android"}, {kApfs, 66269184, 124196858, "macos"}};
  found = find (gpt);
  assert (found.ok && found.layout.macos.first == 66269184 && found.layout.macos.last == 124196858);
  assert (!found.layout.nvram.first);
}

void testNvram ()
{
  // The boot guard partition is optional and must be unique by type and name; the system disk is found either way.
  Gpt gpt;
  gpt.parts[5].type = kApfs;
  Found found = find (gpt);
  assert (found.ok && !found.layout.nvram.first);
  gpt = {};
  gpt.parts[5].name = "macos_nvram2";
  found = find (gpt);
  assert (found.ok && !found.layout.nvram.first);
  gpt = {};
  gpt.parts[5].last = 98253823;
  gpt.parts.insert (gpt.parts.begin () + 6, {kNvram, 98253824, 98254847, "macos_nvram"});
  found = find (gpt);
  assert (found.ok && !found.layout.nvram.first && found.layout.macos.first == 98254848);
}

void testNoSystemDisk ()
{
  Gpt gpt;
  // Earlier versions kept the system volume and the Data overlay in two partitions: neither is the system disk.
  gpt.parts.back () = {kApfs, 98254848, 110835711, "macos_root"};
  gpt.parts.push_back ({kApfs, 110835712, 124196858, "macos_data"});
  assert (refused (gpt, "no macos partition"));
  // Only the Apple APFS type with the exact name counts.
  gpt = {};
  gpt.parts.back ().type = kLinux;
  assert (refused (gpt, "no macos partition"));
  gpt = {};
  gpt.parts.back ().name = "macos1";
  assert (refused (gpt, "no macos partition"));
  gpt = {};
  gpt.parts.back ().name = "maco";
  assert (refused (gpt, "no macos partition"));
  gpt = {};
  gpt.parts.back ().name = "MACOS";
  assert (refused (gpt, "no macos partition"));
  gpt = {};
  gpt.parts.pop_back ();
  assert (refused (gpt, "no macos partition"));
}

void testEntryCount ()
{
  // Every entry of the declared count is searched, in each of the four entry blocks.
  Gpt gpt;
  gpt.lastSlot = 127;
  Found found = find (gpt);
  assert (found.ok && found.layout.macos.first == 98254848);
  // A table of eight entries is one block; entries past the declared count are not part of the table.
  gpt = {};
  gpt.count = 8;
  found = find (gpt);
  assert (found.ok && gReads.size () == 2 && gReads[1].blocks == 1);
  gpt.count = 4;
  assert (refused (gpt, "no macos partition"));
  assert (gReads.size () == 2 && gReads[1].blocks == 1);
  // An entry with no type GUID is unused, whatever its name.
  gpt = {};
  gpt.parts.back ().type = kUnused;
  found = find (gpt);
  assert (!found.ok && !strcmp (found.why, "no macos partition"));
}

void testDuplicate ()
{
  Gpt gpt;
  gpt.parts.back () = {kApfs, 98254848, 110835711, "macos"};
  gpt.parts.push_back ({kApfs, 110835712, 124196858, "macos"});
  Found found = find (gpt);
  assert (!found.ok && !strcmp (found.why, "duplicate macos partition"));
  assert (!gRootDiagnostic.first);
}

void testPartitionChecks ()
{
  Gpt gpt;
  gpt.parts.back ().last = 124196859;
  assert (refused (gpt, "GPT partition bounds"));
  gpt = {};
  gpt.parts.back ().first = 124196858 + 1;
  gpt.parts.back ().last = 124196858;
  assert (refused (gpt, "GPT partition bounds"));
  gpt = {};
  gpt.parts[0].first = 5;
  assert (refused (gpt, "GPT partition bounds"));
  // A write range that overlaps another partition is refused whichever entry comes first.
  gpt = {};
  gpt.parts.back ().first = 98254847;
  assert (refused (gpt, "GPT partition overlap"));
  gpt = {};
  gpt.parts.insert (gpt.parts.begin (), gpt.parts.back ());
  gpt.parts.back () = {kLinux, 124196000, 124196858, "linux_tail"};
  assert (refused (gpt, "GPT partition overlap"));
}

void testHeaderChecks ()
{
  Gpt gpt;
  gpt.breakHeaderCrc = true;
  assert (refused (gpt, "GPT header CRC/revision"));
  gpt = {};
  gpt.revision = 0x00020000;
  assert (refused (gpt, "GPT header CRC/revision"));
  gpt = {};
  gpt.breakEntriesCrc = true;
  assert (refused (gpt, "GPT entries CRC"));
  gpt = {};
  gpt.write ();
  gBlocks[1][0] = 'X';
  Found found {false, "", {}};
  gRootDiagnostic = {};
  found.ok = findStoreLayout (&found.layout, &found.why);
  assert (!found.ok && !strcmp (found.why, "GPT header") && gReads.size () == 1);
  gpt = {};
  gpt.entriesLba = 65;
  assert (refused (gpt, "GPT geometry"));
  gpt = {};
  gpt.count = 129;
  assert (refused (gpt, "GPT geometry"));
  gpt = {};
  gpt.count = 0;
  assert (refused (gpt, "GPT geometry"));
  // The path reads with READ(10): a backup header past its 32-bit LBA range is refused, as is a usable range that
  // runs into the entries or the backup entries.
  gpt = {};
  gpt.backup = uint64_t (UINT32_MAX) + 1;
  assert (refused (gpt, "GPT usable range"));
  gpt = {};
  gpt.firstUsable = 5;
  assert (refused (gpt, "GPT usable range"));
  gpt = {};
  gpt.lastUsable = 124196859;
  gpt.parts.back ().last = 124196859;
  assert (refused (gpt, "GPT usable range"));
}

void testReadFailures ()
{
  Gpt gpt;
  gFailLba = 1;
  assert (refused (gpt, "GPT header read"));
  assert (gReads.size () == 1);
  gFailLba = 4;
  assert (refused (gpt, "GPT entries read"));
  assert (gReads.size () == 2);
  gFailLba = UINT64_MAX;
}
}

int main ()
{
  assert (rootCrc32 (reinterpret_cast<const uint8_t *> ("123456789"), 9) == 0xcbf43926U);
  assert (crc32 (reinterpret_cast<const uint8_t *> ("123456789"), 9) == 0xcbf43926U);
  assert (!strcmp (kMacosName, "macos"));
  // The scratch the driver allocates; the parser reads at most four blocks (128 entries) into it.
  std::vector<uint8_t> scratch (4 * 4096);
  gScratch = scratch.data ();
  testTabletLayout ();
  testNoSystemDisk ();
  testEntryCount ();
  testDuplicate ();
  testNvram ();
  testPartitionChecks ();
  testHeaderChecks ();
  testReadFailures ();
  assert (gLogLines);
  puts ("root publication: ok");
}
