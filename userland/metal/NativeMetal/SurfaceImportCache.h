// SPDX-License-Identifier: MIT
// Idle-grace cache for held IOSurface GPU imports in the render server (WindowServer).
//
// External client windows (Electron, Flutter, Metal apps) cycle a 2-3 buffer IOSurface
// swapchain owned in the client process. CoreAnimation retains only the currently presented
// IOSurfaceRef in WindowServer, so the prior swapchain buffer drops to retain count 1
// (only the import cache) on every frame flip. Because userspace CFGetRetainCount() only
// observes this process's retains (not kernel-wide IOSurface lifetime across processes),
// evicting immediately on retain count <= 1 unmaps the surface from WindowServer's VA space
// and forces a full BoUnmap/BoFree + BoImport/BoMap on every frame.
//
// In the render server, touch() never evicts synchronously on ws_main_thread; orphaned
// entries (retainCount <= 1) record the timestamp they were first observed orphaned and are
// reclaimed on command-buffer completion or watchIdleMemory()'s existing 2 s utility timer
// once orphaned for kSurfaceImportGraceUs (or immediately while memory pressure is raised,
// on org.unixnu.piano.gpu-reclaim, or when graceUs == 0), bounded by kSurfaceImportMaxOrphanBytes
// and kSurfaceImportMaxOrphanEntries so rapid window-resize churn cannot pin unbounded wired RAM.
#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <map>
#include <utility>
#include <vector>

static constexpr uint64_t kSurfaceImportGraceUs = 2000000ULL;
static constexpr uint64_t kSurfaceImportMaxOrphanBytes = 256ULL << 20;
static constexpr size_t kSurfaceImportMaxOrphanEntries = 64;

struct SurfaceImportKey {
    uint64_t identity;
    uint64_t address;
    uint64_t bytes;

    bool operator<(const SurfaceImportKey &o) const {
        if (identity != o.identity) return identity < o.identity;
        if (address != o.address) return address < o.address;
        return bytes < o.bytes;
    }
};

template <typename Buffer, typename Surface>
class SurfaceImportCache {
public:
    struct Entry {
        Buffer buffer;
        Surface surface;
        uint64_t orphanSinceUs;  // 0 while externally retained or freshly touched
    };

    size_t size() const { return entries_.size(); }

    template <typename Fn>
    void forEach(Fn &&fn) const {
        for (const auto &kv : entries_) fn(kv.first, kv.second);
    }

    // Records or refreshes `key` without pruning. Any replaced buffer is moved to `gone`
    // so callers always release buffers outside the cache lock.
    void touch(const SurfaceImportKey &key, Buffer buffer, Surface surface,
               std::vector<Buffer> &gone) {
        auto it = entries_.find(key);
        if (it != entries_.end()) {
            if (it->second.buffer != buffer) {
                gone.push_back(std::move(it->second.buffer));
                it->second.buffer = std::move(buffer);
                it->second.surface = surface;
            }
            it->second.orphanSinceUs = 0;
        } else {
            entries_.emplace(key, Entry{std::move(buffer), surface, 0});
        }
    }

    template <typename RetainCountFn>
    void prune(uint64_t nowUs, uint64_t graceUs, bool forceAll, RetainCountFn &&retainCount,
               std::vector<Buffer> &gone,
               uint64_t maxOrphanBytes = kSurfaceImportMaxOrphanBytes,
               size_t maxOrphanEntries = kSurfaceImportMaxOrphanEntries) {
        if (forceAll) {
            gone.reserve(gone.size() + entries_.size());
            for (auto &kv : entries_) gone.push_back(std::move(kv.second.buffer));
            entries_.clear();
            return;
        }
        using MapIter = typename std::map<SurfaceImportKey, Entry>::iterator;
        std::vector<MapIter> orphans;
        uint64_t orphanBytes = 0;
        for (auto it = entries_.begin(); it != entries_.end();) {
            if (retainCount(it->second.surface) > 1) {
                it->second.orphanSinceUs = 0;
                ++it;
                continue;
            }
            if (graceUs == 0) {
                gone.push_back(std::move(it->second.buffer));
                it = entries_.erase(it);
                continue;
            }
            if (it->second.orphanSinceUs == 0) {
                it->second.orphanSinceUs = nowUs ? nowUs : 1;
            } else if (nowUs >= it->second.orphanSinceUs &&
                       (nowUs - it->second.orphanSinceUs) >= graceUs) {
                gone.push_back(std::move(it->second.buffer));
                it = entries_.erase(it);
                continue;
            }
            orphans.push_back(it);
            orphanBytes += it->first.bytes;
            ++it;
        }
        if (orphans.size() > maxOrphanEntries || orphanBytes > maxOrphanBytes) {
            std::sort(orphans.begin(), orphans.end(), [](const MapIter &a, const MapIter &b) {
                if (a->second.orphanSinceUs != b->second.orphanSinceUs)
                    return a->second.orphanSinceUs < b->second.orphanSinceUs;
                return a->first < b->first;
            });
            size_t remCount = orphans.size();
            for (const MapIter &it : orphans) {
                if (remCount <= maxOrphanEntries && orphanBytes <= maxOrphanBytes) break;
                const uint64_t sz = it->first.bytes;
                gone.push_back(std::move(it->second.buffer));
                entries_.erase(it);
                --remCount;
                orphanBytes = (orphanBytes >= sz) ? (orphanBytes - sz) : 0;
            }
        }
    }

private:
    std::map<SurfaceImportKey, Entry> entries_;
};
