// SPDX-License-Identifier: BSD-2-Clause-Patent
// Origin: https://github.com/lenzhang/UniXNU-xiaomipad8pro @ 2438556c77c90c22c7b76e57eb8b40c44b35f1af, package/NativeUfs/RootLayout.h
// leozhang, 2026-11-18: video: dispose output surface references without stopping the task client
#pragma once
// Shared production parser. Requires hostRead4k, diagnostics and C memory primitives.
// ---- LUN 0 GPT: the macos partition, which holds the system disk's store ------------------------------------------------
struct StoreLayout {
  PartitionRange macos;                   // 4096-byte LBAs on LUN 0
  PartitionRange nvram;                   // macos_nvram, the boot guard counters (boot_guard.h); zero when absent or duplicated
  uint64_t gptEntriesLba;                 // GPT facts recorded for the persistent store's before/after comparison
  uint32_t gptHeaderCrc, gptEntriesCrc, gptEntryCount;
};

// UniXNU-piano: allocated in NativeUfs::start (k27 links native kexts into gaps of the kernel collection, where a 128 KiB
// __bss does not fit).
static uint8_t *gScratch;

static uint32_t le32 (const uint8_t *at)
{
  return uint32_t (at[0]) | (uint32_t (at[1]) << 8) | (uint32_t (at[2]) << 16) | (uint32_t (at[3]) << 24);
}

static uint64_t le64 (const uint8_t *at)
{
  return uint64_t (le32 (at)) | (uint64_t (le32 (at + 4)) << 32);
}

// GPT uses the reflected IEEE CRC32 polynomial. The header CRC field is zero
// during its own checksum; array CRC covers exactly count * entrySize bytes.
static uint32_t rootCrc32 (const uint8_t *data, size_t bytes, bool header = false)
{
  uint32_t crc = 0xffffffffU;
  for (size_t i = 0; i < bytes; ++i) {
    crc ^= header && i >= 16 && i < 20 ? 0 : data[i];
    for (unsigned bit = 0; bit < 8; ++bit)
      crc = (crc >> 1) ^ (0xedb88320U & (0U - (crc & 1)));
  }
  return ~crc;
}

static bool rootEntryUsed (const uint8_t *entry)
{
  uint8_t used = 0;
  for (unsigned i = 0; i < 16; ++i) used |= entry[i];
  return used != 0;
}

// Find the Apple APFS partition named "macos" in LUN 0's primary GPT (4096-byte sectors). Read-only. Fails, with the reason in
// *why, when the GPT is unusable or there is no such partition (a tablet with the separate system and Data partitions of earlier
// versions has none: it installs anew).
static bool findStoreLayout (StoreLayout *layout, const char **why)
{
  rootStage ("GPT header");
  bzero (layout, sizeof (*layout));
  if (hostRead4k (0, 1, 1, gScratch) != kIOReturnSuccess) {
    *why = "GPT header read";
    return false;
  }
  if (le32 (gScratch) != 0x20494645U || le32 (gScratch + 4) != 0x54524150U || le32 (gScratch + 84) != 128) {
    *why = "GPT header";
    return false;
  }
  uint32_t headerBytes = le32 (gScratch + 12);
  if (le32 (gScratch + 8) != 0x00010000 || headerBytes < 92 || headerBytes > 4096 ||
      le32 (gScratch + 20) || le64 (gScratch + 24) != 1 ||
      rootCrc32 (gScratch, headerBytes, true) != le32 (gScratch + 16)) {
    *why = "GPT header CRC/revision";
    return false;
  }
  uint64_t backup = le64 (gScratch + 32), first = le64 (gScratch + 40), last = le64 (gScratch + 48);
  uint32_t entriesCrc = le32 (gScratch + 88);
  uint64_t entriesLba = le64 (gScratch + 72);
  uint32_t count = le32 (gScratch + 80);
  layout->gptHeaderCrc = le32 (gScratch + 16);
  layout->gptEntriesCrc = entriesCrc;
  layout->gptEntriesLba = entriesLba;
  layout->gptEntryCount = count;
  if (entriesLba < 2 || entriesLba > 64 || !count || count > 128) {
    *why = "GPT geometry";
    return false;
  }
  uint32_t blocks = (count * 128 + 4095) / 4096;
  // This path uses READ(10), so reject geometry beyond its actual LBA range.
  if (first < entriesLba + blocks || last < first || backup <= last || backup > UINT32_MAX ||
      backup - last <= blocks) {
    *why = "GPT usable range";
    return false;
  }
  rootStage ("GPT entries");
  if (hostRead4k (0, entriesLba, blocks, gScratch) != kIOReturnSuccess) {
    *why = "GPT entries read";
    return false;
  }
  if (rootCrc32 (gScratch, count * 128) != entriesCrc) {
    *why = "GPT entries CRC";
    return false;
  }
  // GPT encodes the first three GUID fields little-endian.
  static const uint8_t apfs[] = { 0xef,0x57,0x34,0x7c,0,0,0xaa,0x11,0xaa,0x11,0,0x30,0x65,0x43,0xec,0xac };
  static const uint8_t nvramType[] = BOOT_GUARD_PART_TYPE_GPT;
  unsigned nvrams = 0;
  for (uint32_t index = 0; index < count; index++) {
    const uint8_t *entry = gScratch + index * 128;
    if (!rootEntryUsed (entry)) continue;
    uint64_t entryFirst = le64 (entry + 32), entryLast = le64 (entry + 40);
    if (entryFirst < first || entryLast < entryFirst || entryLast > last) {
      *why = "GPT partition bounds";
      return false;
    }
    for (uint32_t prior = 0; prior < index; ++prior) {
      const uint8_t *other = gScratch + prior * 128;
      if (rootEntryUsed (other) && entryFirst <= le64 (other + 40) && le64 (other + 32) <= entryLast) {
        *why = "GPT partition overlap";
        return false;
      }
    }
    char label[37] = {};
    for (unsigned i = 0; i < 36; ++i) {
      unsigned ch = entry[56 + 2*i] | (unsigned (entry[57 + 2*i]) << 8);
      if (!ch) break;
      label[i] = ch >= 32 && ch <= 126 ? char (ch) : '?';
    }
    IOLog ("NativeUfs: GPT LUN0 entry=%u name=%s type=%08x-%04x-%04x-%02x%02x-%02x%02x%02x%02x%02x%02x first=%llu last=%llu\n",
           index + 1, label, le32 (entry), entry[4] | (entry[5] << 8), entry[6] | (entry[7] << 8),
           entry[8], entry[9], entry[10], entry[11], entry[12], entry[13], entry[14], entry[15], entryFirst, entryLast);
    if (!memcmp (entry, nvramType, sizeof (nvramType)) && !strcmp (label, BOOT_GUARD_PART_NAME)) {
      layout->nvram = { entryFirst, entryLast };
      ++nvrams;
      continue;
    }
    if (memcmp (entry, apfs, sizeof (apfs)) || strcmp (label, kMacosName)) continue;
    if (layout->macos.first) {
      *why = "duplicate macos partition";
      return false;
    }
    layout->macos = { entryFirst, entryLast };
  }
  if (!layout->macos.first) {
    *why = "no macos partition";
    return false;
  }
  if (nvrams != 1) layout->nvram = {};
  gRootDiagnostic.first = layout->macos.first;
  gRootDiagnostic.last = layout->macos.last;
  return true;
}
