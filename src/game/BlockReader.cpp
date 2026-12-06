#include "game/BlockReader.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <climits>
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

// ---- minimap ----

constexpr int kMapCallsPerFrame = 3000; // block reads per frame for the minimap
constexpr int kMapPublishFrames = 10;
constexpr int kFullRescanPasses = 8; // a column is read in full again after this many passes (else just checked)

std::atomic_bool gMapOn{false};
std::atomic_int gMapRadius{56}, gMapCaveMode{0};
std::shared_ptr<const MinimapSnapshot> gMapSnap; // under gMutex

enum Kind : std::uint8_t { kAir, kSolid, kWater, kFoliage };

struct MapState {
  std::unordered_map<std::uint64_t, MapColumn> cache; // by column
  std::unordered_map<const BlockInfo *, Kind> kinds;
  std::vector<std::pair<int, int>> order; // offsets, nearest first
  int orderRadius = -1;
  std::size_t cursor = 0;
  std::uint32_t pass = 1;
  int passX = 0, passZ = 0, feetY = 0;
  bool cave = false;
  int caveTop = INT_MIN;        // cave view: where columns are read from (head height)
  bool cacheCave = false;       // what the cache was read with
  int cacheTop = INT_MIN;
  std::uint64_t frame = 0;
  bool wasOn = false;
} gMapState;

std::uint64_t columnKey(int x, int z) {
  return (std::uint64_t(std::uint32_t(x)) << 32) | std::uint64_t(std::uint32_t(z));
}

Kind kindOf(const BlockInfo *b) {
  auto &kinds = gMapState.kinds;
  if (auto it = kinds.find(b); it != kinds.end()) return it->second;
  const std::string &n = b->name;
  Kind k = kSolid;
  if (n == "minecraft:air" || n == "minecraft:structure_void" || n == "minecraft:barrier" ||
      n.find("light_block") != std::string::npos || n == "minecraft:cave_air" || n == "minecraft:void_air")
    k = kAir;
  else if (n == "minecraft:water" || n == "minecraft:flowing_water")
    k = kWater;
  else if (n.find("leaves") != std::string::npos || n.ends_with("_log") || n == "minecraft:vine")
    k = kFoliage;
  kinds.emplace(b, k);
  return k;
}

/** The block at a position, or null if unreadable. */
const BlockInfo *mapBlock(const ReadableMap &map, int x, int y, int z, int &calls) {
  calls++;
  return infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(x, y, z)));
}

bool isAir(const BlockInfo *b) { return !b || kindOf(b) == kAir; }

/** Reads a column from `start` down to `bottom`; `hint`: where the top probably is (a neighbour's top). */
MapColumn scanColumn(const ReadableMap &map, int x, int z, int top, int bottom, int hint, bool cave, int &calls) {
  MapColumn c;
  c.scanned = true;
  c.pass = gMapState.pass;
  int y = cave ? top : std::clamp(hint + 6, bottom, top);
  const BlockInfo *b = mapBlock(map, x, y, z, calls);
  if (!isAir(b)) {
    if (cave) { // solid at head height: a wall
      c.block = b;
      c.y = std::int16_t(y);
      c.wall = true;
      return c;
    }
    // Inside the ground (a hill): up until air.
    while (y < top) {
      const BlockInfo *above = mapBlock(map, x, y + 1, z, calls);
      if (isAir(above)) break;
      y++;
      b = above;
    }
  } else {
    while (y > bottom) {
      y--;
      b = mapBlock(map, x, y, z, calls);
      if (!isAir(b)) break;
    }
    if (isAir(b)) return c; // nothing: not loaded, or the void
  }
  c.block = b;
  c.y = std::int16_t(y);
  if (kindOf(b) == kWater) {
    int d = 1;
    while (d < 12 && y - d > bottom) {
      const BlockInfo *under = mapBlock(map, x, y - d, z, calls);
      if (!under || kindOf(under) != kWater) break;
      d++;
    }
    c.depth = std::uint8_t(d);
  }
  return c;
}

/** Whether a column read before still looks the same: its top block is there with air above it. */
bool stillValid(const ReadableMap &map, int x, int z, const MapColumn &c, int top, int &calls) {
  if (!c.block) return false;
  if (mapBlock(map, x, c.y, z, calls) != c.block) return false;
  if (c.wall) return true;
  for (int y = c.y + 1; y <= std::min(int(c.y) + 2, top); y++)
    if (!isAir(mapBlock(map, x, y, z, calls))) return false;
  return true;
}

void minimapFrame(const ReadableMap &map, const float *cameraPos) {
  auto &st = gMapState;
  const bool on = gMapOn.load(std::memory_order_relaxed);
  if (!on) {
    if (st.wasOn) {
      st = MapState{};
      std::lock_guard lock(gMutex);
      gMapSnap.reset();
    }
    return;
  }
  st.wasOn = true;
  st.frame++;
  const int radius = std::clamp(gMapRadius.load(), 8, 160);
  if (radius != st.orderRadius) {
    st.order.clear();
    for (int dz = -radius; dz <= radius; dz++)
      for (int dx = -radius; dx <= radius; dx++) st.order.emplace_back(dx, dz);
    std::stable_sort(st.order.begin(), st.order.end(), [](const auto &a, const auto &b) {
      return a.first * a.first + a.second * a.second < b.first * b.first + b.second * b.second;
    });
    st.orderRadius = radius;
    st.cursor = 0;
  }
  const int px = int(std::floor(cameraPos[0])), pz = int(std::floor(cameraPos[2]));
  const int feet = int(std::floor(cameraPos[1] - 1.62f + 0.01f));
  int calls = 0;
  if (st.cursor == 0) { // a new pass, around where the player is now
    st.passX = px;
    st.passZ = pz;
    st.feetY = feet;
    const int mode = gMapCaveMode.load();
    bool cave = mode == 2;
    if (mode == 0) { // under a roof (not leaves or logs): the cave view
      for (int y = feet + 2; y <= std::min(feet + 40, 319) && !cave; y++) {
        const BlockInfo *b = mapBlock(map, px, y, pz, calls);
        cave = b && kindOf(b) == kSolid;
      }
    }
    st.cave = cave;
    st.caveTop = feet + 1;
    if (cave != st.cacheCave || (cave && std::abs(st.caveTop - st.cacheTop) >= 2)) {
      st.cache.clear();
      st.cacheCave = cave;
      st.cacheTop = st.caveTop;
    }
  }
  const int top = std::clamp(st.cave ? st.caveTop : st.feetY + 48, -63, 319);
  const int bottom = std::clamp(st.cave ? st.caveTop - 24 : st.feetY - 64, -64, top - 1);
  while (calls < kMapCallsPerFrame && st.cursor < st.order.size()) {
    const auto [dx, dz] = st.order[st.cursor++];
    const int x = st.passX + dx, z = st.passZ + dz;
    auto &cell = st.cache[columnKey(x, z)];
    if (cell.scanned) {
      if (!cell.block && st.pass - cell.pass < 4) continue; // nothing there lately: not every pass
      if (cell.block && st.pass - cell.pass < kFullRescanPasses && stillValid(map, x, z, cell, top, calls)) continue;
    }
    int hint = cell.block ? cell.y : st.feetY;
    if (!cell.block)
      for (auto [ox, oz] : {std::pair{-1, 0}, std::pair{1, 0}, std::pair{0, -1}, std::pair{0, 1}})
        if (auto it = st.cache.find(columnKey(x + ox, z + oz)); it != st.cache.end() && it->second.block) {
          hint = it->second.y;
          break;
        }
    cell = scanColumn(map, x, z, top, bottom, hint, st.cave, calls);
  }
  if (st.cursor >= st.order.size()) {
    st.cursor = 0;
    st.pass++;
  }
  if (st.frame % kMapPublishFrames != 0) return;
  // Forget columns far from the player.
  const std::size_t side = std::size_t(2 * radius + 1);
  if (st.cache.size() > 3 * side * side) {
    const int keep = radius * 3 / 2;
    std::erase_if(st.cache, [&](const auto &kv) {
      const int x = int(std::int32_t(std::uint32_t(kv.first >> 32))), z = int(std::int32_t(std::uint32_t(kv.first)));
      return std::abs(x - px) > keep || std::abs(z - pz) > keep;
    });
  }
  auto snap = std::make_shared<MinimapSnapshot>();
  snap->centerX = px;
  snap->centerZ = pz;
  snap->radius = radius;
  snap->cave = st.cave;
  snap->cells.resize(side * side);
  for (int dz = -radius; dz <= radius; dz++)
    for (int dx = -radius; dx <= radius; dx++)
      if (auto it = st.cache.find(columnKey(px + dx, pz + dz)); it != st.cache.end())
        snap->cells[std::size_t(dz + radius) * side + std::size_t(dx + radius)] = it->second;
  std::lock_guard lock(gMutex);
  gMapSnap = std::move(snap);
}

} // namespace

void setMinimapScan(bool on, int radius, int caveMode) {
  gMapRadius = radius;
  gMapCaveMode = caveMode;
  gMapOn = on;
}

std::shared_ptr<const MinimapSnapshot> minimapSnapshot() {
  std::lock_guard lock(gMutex);
  return gMapSnap;
}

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
    gMapState = MapState{};
    std::lock_guard lock(gMutex);
    gSnapshot.reset();
    gExtraSnapshot.reset();
    gMapSnap.reset();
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
    gMapState = MapState{}; // another dimension: the columns read are not there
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
  minimapFrame(map, cameraPos);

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
