#include "game/BlockReader.h"

#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <mutex>

#include "game/BlockTag.h"
#include "game/Memory.h"

namespace lamium::game {

namespace {

constexpr std::size_t kGetBlockSlot = 2; // after the two destructors: getBlock(BlockPos const&) const
constexpr std::size_t kGetExtraBlockSlot = 5; // getExtraBlock(BlockPos const&) const: the second layer
constexpr std::size_t kPerFrame = 1200;

struct BlockPos {
  int x, y, z;
};
using GetBlockFn = const void *(*)(const void *self, const BlockPos *pos);

std::mutex gMutex; // queries, snapshot, status
std::vector<schematic::Vec3i> gQueries, gExtraQueries;
std::uint64_t gQueryGen = 0;
std::shared_ptr<const BlockSnapshot> gSnapshot, gExtraSnapshot;
std::string gStatus = "方块读取：等待进入世界";
std::string gReport;

// Render thread only.
std::uintptr_t gSource = 0;        // the IConstBlockSource
std::size_t gSourceOffset = 0;     // its field in the renderer
const void *gLastRenderer = nullptr;
std::unordered_map<std::uintptr_t, std::unique_ptr<BlockInfo>> gInfos; // by Block address
std::vector<schematic::Vec3i> gWork, gExtraWork;
std::uint64_t gWorkGen = ~0ull;
std::size_t gCursor = 0; // over gWork, then gExtraWork
std::shared_ptr<BlockSnapshot> gPending, gPendingExtra;
std::uint64_t gFramesSinceSearch = 0;
std::string gFeetName;

bool inModule(std::uintptr_t p, std::uintptr_t lo, std::uintptr_t hi) { return p >= lo && p < hi; }

BlockTagReader gTags;

const BlockInfo *infoFor(const ReadableMap &map, std::uintptr_t block) {
  if (auto it = gInfos.find(block); it != gInfos.end()) return it->second.get();
  auto info = std::make_unique<BlockInfo>();
  if (!gTags.read(map, block, *info)) return nullptr;
  return gInfos.emplace(block, std::move(info)).first->second.get();
}

/** The renderer field holding the block source: an object whose dynamic type is a BlockSource. */
bool findSource(const std::uint8_t *renderer, std::size_t len, const ReadableMap &map, std::uintptr_t lo,
                std::uintptr_t hi) {
  for (std::size_t off = 0; off + 8 <= len; off += 8) {
    std::uintptr_t p;
    std::memcpy(&p, renderer + off, 8);
    if (untag(p) < 0x10000 || (p & 7)) continue;
    const std::string type = typeNameOf(map, p);
    if (type != "11BlockSource") continue; // not the tessellator's or other look-alikes
    auto vptr = map.read<std::uintptr_t>(p);
    auto offsetToTop = vptr ? map.read<std::int64_t>(*vptr - 16) : std::nullopt;
    if (!offsetToTop || *offsetToTop != 0) continue; // must be the primary vtable, where slot 2 is getBlock
    auto fn = vptr ? map.read<std::uintptr_t>(*vptr + kGetBlockSlot * 8) : std::nullopt;
    if (!fn || !inModule(*fn, lo, hi)) continue;
    gSource = p;
    gSourceOffset = off;
    char buf[160];
    std::snprintf(buf, sizeof(buf), "block_source=+0x%zx %s getBlock=+0x%" PRIxPTR "\n", off, type.c_str(), *fn - lo);
    gReport = buf;
    return true;
  }
  return false;
}

const void *getBlock(int x, int y, int z, bool extra = false) {
  const BlockPos pos{x, y, z};
  const auto vptr = *reinterpret_cast<const std::uintptr_t *>(gSource);
  const auto fn = *reinterpret_cast<const GetBlockFn *>(vptr + (extra ? kGetExtraBlockSlot : kGetBlockSlot) * 8);
  return fn(reinterpret_cast<const void *>(gSource), &pos);
}

} // namespace

void setBlockQueries(std::vector<schematic::Vec3i> positions, std::vector<schematic::Vec3i> extra) {
  std::lock_guard lock(gMutex);
  gQueries = std::move(positions);
  gExtraQueries = std::move(extra);
  gQueryGen++;
}

std::shared_ptr<const BlockSnapshot> extraSnapshot() {
  std::lock_guard lock(gMutex);
  return gExtraSnapshot;
}

std::shared_ptr<const BlockSnapshot> blockSnapshot() {
  std::lock_guard lock(gMutex);
  return gSnapshot;
}

std::string blockReaderStatus() {
  std::lock_guard lock(gMutex);
  return gStatus;
}

std::string blockReaderReport() {
  std::lock_guard lock(gMutex);
  return gReport;
}

void blockReaderFrame(const std::uint8_t *renderer, std::size_t rendererLen, const ReadableMap &map,
                      std::uintptr_t moduleLo, std::uintptr_t moduleHi, const float *cameraPos) {
  if (renderer != gLastRenderer) { // new world: everything is found again
    gLastRenderer = renderer;
    gSource = 0;
    gFramesSinceSearch = 1000;
    gPending.reset();
    gPendingExtra.reset();
    gCursor = 0;
    std::lock_guard lock(gMutex);
    gSnapshot.reset();
    gExtraSnapshot.reset();
  }
  if (!gSource) {
    if (++gFramesSinceSearch < 60) return;
    gFramesSinceSearch = 0;
    if (!findSource(renderer, rendererLen, map, moduleLo, moduleHi)) {
      std::lock_guard lock(gMutex);
      gStatus = "方块读取：没找到 BlockSource";
      return;
    }
  }
  // The field may be replaced (dimension change): check it still points at the source.
  std::uintptr_t now;
  std::memcpy(&now, renderer + gSourceOffset, 8);
  if (now != gSource) {
    gSource = 0;
    return;
  }

  // Block under the feet, as a visible check that reading works.
  {
    const int fx = int(std::floor(cameraPos[0])), fy = int(std::floor(cameraPos[1] - 1.62f + 0.01f)) - 1,
              fz = int(std::floor(cameraPos[2]));
    const auto *info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(fx, fy, fz)));
    gFeetName = info ? info->name : "?";
  }

  {
    std::lock_guard lock(gMutex);
    if (gWorkGen != gQueryGen) {
      gWork = gQueries;
      gExtraWork = gExtraQueries;
      gWorkGen = gQueryGen;
      gCursor = 0;
      gPending.reset();
      gPendingExtra.reset();
    }
  }
  if (!gPending) gPending = std::make_shared<BlockSnapshot>();
  if (!gPendingExtra) gPendingExtra = std::make_shared<BlockSnapshot>();
  std::size_t done = 0, failed = 0;
  const std::size_t total = gWork.size() + gExtraWork.size();
  for (; gCursor < total && done < kPerFrame; gCursor++, done++) {
    const bool extra = gCursor >= gWork.size();
    const auto &q = extra ? gExtraWork[gCursor - gWork.size()] : gWork[gCursor];
    const auto *info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(q.x, q.y, q.z, extra)));
    if (!info) {
      failed++;
      continue;
    }
    (*(extra ? gPendingExtra : gPending))[packPos(q.x, q.y, q.z)] = info;
  }
  std::lock_guard lock(gMutex);
  if (gCursor >= total) { // pass complete: publish and start over
    gSnapshot = std::move(gPending);
    gExtraSnapshot = std::move(gPendingExtra);
    gPending.reset();
    gPendingExtra.reset();
    gCursor = 0;
  }
  char buf[256];
  std::snprintf(buf, sizeof(buf), "方块读取：脚下 %s  已知方块 %zu 种  检查 %zu 格%s", gFeetName.c_str(), gInfos.size(),
                gWork.size(), failed ? "（有读不出的）" : "");
  gStatus = buf;
  if (gTags.tagOffset() != SIZE_MAX && gReport.find("tag_offset") == std::string::npos) {
    std::snprintf(buf, sizeof(buf), "tag_offset=0x%zx\n", gTags.tagOffset());
    gReport += buf;
  }
}

} // namespace lamium::game
