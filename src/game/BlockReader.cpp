#include "game/BlockReader.h"

#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <mutex>

#include "game/Memory.h"

namespace lamium::game {

namespace {

constexpr std::size_t kGetBlockSlot = 2; // after the two destructors: getBlock(BlockPos const&) const
constexpr std::size_t kPerFrame = 1200;
constexpr std::size_t kBlockScan = 0x300; // bytes of a Block searched for its serialization tag

struct BlockPos {
  int x, y, z;
};
using GetBlockFn = const void *(*)(const void *self, const BlockPos *pos);

std::mutex gMutex; // queries, snapshot, status
std::vector<schematic::Vec3i> gQueries;
std::uint64_t gQueryGen = 0;
std::shared_ptr<const BlockSnapshot> gSnapshot;
std::string gStatus = "方块读取：等待进入世界";
std::string gReport;

// Render thread only.
std::uintptr_t gSource = 0;        // the IConstBlockSource
std::size_t gSourceOffset = 0;     // its field in the renderer
const void *gLastRenderer = nullptr;
std::size_t gTagOffset = SIZE_MAX; // CompoundTag inside Block
std::unordered_map<std::uintptr_t, std::unique_ptr<BlockInfo>> gInfos; // by Block address
std::vector<schematic::Vec3i> gWork;
std::uint64_t gWorkGen = ~0ull;
std::size_t gCursor = 0;
std::shared_ptr<BlockSnapshot> gPending;
std::uint64_t gFramesSinceSearch = 0;
std::string gFeetName;

bool inModule(std::uintptr_t p, std::uintptr_t lo, std::uintptr_t hi) { return p >= lo && p < hi; }

// libc++ std::map node: left, right, parent, is_black (padded), then the value (key string, mapped value).
constexpr std::size_t kNodeLeft = 0, kNodeRight = 8, kNodeValue = 32, kMappedAfterKey = 24;

/** Reads a CompoundTag (vptr, std::map) into states; depth 1 only for "states". */
bool readCompound(const ReadableMap &map, std::uintptr_t tag, std::string *name, schematic::StateMap *states,
                  int depth) {
  if (typeNameOf(map, tag) != "11CompoundTag") return false;
  auto root = map.read<std::uintptr_t>(tag + 16); // map: begin node, end node (its left = root), size
  auto size = map.read<std::uint64_t>(tag + 24);
  if (!root || !size || *size > 256) return false;
  std::vector<std::uintptr_t> stack;
  if (*root) stack.push_back(*root);
  std::size_t visited = 0;
  while (!stack.empty() && visited < 300) {
    const auto node = stack.back();
    stack.pop_back();
    visited++;
    auto l = map.read<std::uintptr_t>(node + kNodeLeft), r = map.read<std::uintptr_t>(node + kNodeRight);
    if (!l || !r) return false;
    if (*l) stack.push_back(*l);
    if (*r) stack.push_back(*r);
    auto key = readCxxString(map, node + kNodeValue);
    if (!key) return false;
    const std::uintptr_t value = node + kNodeValue + kMappedAfterKey; // a Tag object inside the variant
    const std::string type = typeNameOf(map, value);
    if (depth == 0) {
      if (*key == "name" && type == "9StringTag" && name) {
        if (auto s = readCxxString(map, value + 8)) *name = *s;
      } else if (*key == "states" && type == "11CompoundTag" && states) {
        readCompound(map, value, nullptr, states, 1);
      }
      continue;
    }
    if (!states) continue;
    if (type == "7ByteTag") {
      if (auto v = map.read<std::uint8_t>(value + 8)) states->emplace(*key, std::int32_t(*v));
    } else if (type == "8ShortTag") {
      if (auto v = map.read<std::int16_t>(value + 8)) states->emplace(*key, std::int32_t(*v));
    } else if (type == "6IntTag") {
      if (auto v = map.read<std::int32_t>(value + 8)) states->emplace(*key, *v);
    } else if (type == "9StringTag") {
      if (auto v = readCxxString(map, value + 8)) states->emplace(*key, *v);
    }
  }
  return true;
}

/** Finds where Block keeps its serialization tag (a CompoundTag with a "name"). */
bool findTagOffset(const ReadableMap &map, std::uintptr_t block) {
  if (typeNameOf(map, block) != "5Block") return false;
  for (std::size_t off = 8; off + 8 <= kBlockScan; off += 8) {
    std::string name;
    if (readCompound(map, block + off, &name, nullptr, 0) && name.find(':') != std::string::npos) {
      gTagOffset = off;
      return true;
    }
  }
  return false;
}

const BlockInfo *infoFor(const ReadableMap &map, std::uintptr_t block) {
  if (auto it = gInfos.find(block); it != gInfos.end()) return it->second.get();
  if (gTagOffset == SIZE_MAX && !findTagOffset(map, block)) return nullptr;
  auto info = std::make_unique<BlockInfo>();
  if (typeNameOf(map, block) != "5Block" ||
      !readCompound(map, block + gTagOffset, &info->name, &info->states, 0) || info->name.empty())
    return nullptr;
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

const void *getBlock(int x, int y, int z) {
  const BlockPos pos{x, y, z};
  const auto vptr = *reinterpret_cast<const std::uintptr_t *>(gSource);
  const auto fn = *reinterpret_cast<const GetBlockFn *>(vptr + kGetBlockSlot * 8);
  return fn(reinterpret_cast<const void *>(gSource), &pos);
}

} // namespace

void setBlockQueries(std::vector<schematic::Vec3i> positions) {
  std::lock_guard lock(gMutex);
  gQueries = std::move(positions);
  gQueryGen++;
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
    gCursor = 0;
    std::lock_guard lock(gMutex);
    gSnapshot.reset();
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
      gWorkGen = gQueryGen;
      gCursor = 0;
      gPending.reset();
    }
  }
  if (!gPending) gPending = std::make_shared<BlockSnapshot>();
  std::size_t done = 0, failed = 0;
  for (; gCursor < gWork.size() && done < kPerFrame; gCursor++, done++) {
    const auto &q = gWork[gCursor];
    const auto *info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(q.x, q.y, q.z)));
    if (!info) {
      failed++;
      continue;
    }
    (*gPending)[packPos(q.x, q.y, q.z)] = info;
  }
  std::lock_guard lock(gMutex);
  if (gCursor >= gWork.size()) { // pass complete: publish and start over
    gSnapshot = std::move(gPending);
    gPending.reset();
    gCursor = 0;
  }
  char buf[256];
  std::snprintf(buf, sizeof(buf), "方块读取：脚下 %s  已知方块 %zu 种  检查 %zu 格%s", gFeetName.c_str(), gInfos.size(),
                gWork.size(), failed ? "（有读不出的）" : "");
  gStatus = buf;
  if (gTagOffset != SIZE_MAX && gReport.find("tag_offset") == std::string::npos) {
    std::snprintf(buf, sizeof(buf), "tag_offset=0x%zx\n", gTagOffset);
    gReport += buf;
  }
}

} // namespace lamium::game
