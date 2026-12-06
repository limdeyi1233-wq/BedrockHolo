#include "game/BlockReader.h"

#include <algorithm>
#include <atomic>
#include <cinttypes>
#include <cmath>
#include <cstdio>
#include <mutex>

#include "game/BlockTag.h"
#include "game/Memory.h"
#include "render/Projection.h"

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

// ---- light levels ----

constexpr int kLightCallsPerFrame = 2500;

std::atomic_bool gLightOn{false};
std::atomic_int gLightRadius{12}, gLightHeight{8};
std::shared_ptr<const LightSnapshot> gLightSnap; // under gMutex
std::string gLightProblem;                       // under gMutex

// BlockSource::_getRawBrightness(pos, skyDarken, accountForNight): the brightest of the block light and the sky
// light minus skyDarken. Found inside getBrightness (a virtual function), which calls it.
using RawBrightnessFn = std::uint8_t (*)(const void *self, const BlockPos *pos, std::uint8_t skyDarken, bool night);
RawBrightnessFn gRawBrightness = nullptr;
bool gRawSearched = false;

struct LightState {
  std::unordered_map<const BlockInfo *, std::uint8_t> kinds;
  int minX = 0, minY = 0, minZ = 0, sx = 0, sy = 0, sz = 0;
  std::vector<std::uint8_t> grid;
  std::size_t cursor = 0; // over the grid, then over the candidates
  std::vector<LightCell> candidates;
  std::size_t lightCursor = 0;
  bool active = false;
} gLight;

constexpr std::uint32_t kMovW3_1 = 0x52800023;   // mov w3, #1
constexpr std::uint32_t kAndX2X0_FF = 0x92401C02; // and x2, x0, #0xff

RawBrightnessFn findRawBrightness(std::uintptr_t lo, std::uintptr_t hi, std::string &why) {
  const auto vptr = *reinterpret_cast<const std::uintptr_t *>(gSource);
  // getBrightness is slot 25 on 1.26; look around it should another version move it.
  std::vector<int> order{25};
  for (int i = 2; i < 70; i++)
    if (i != 25) order.push_back(i);
  for (int slot : order) {
    const auto fn = *reinterpret_cast<const std::uintptr_t *>(vptr + std::size_t(slot) * 8);
    if (!inModule(fn, lo, hi) || (fn & 3)) continue;
    const auto *w = reinterpret_cast<const std::uint32_t *>(fn);
    for (int i = 1; i < 24; i++) {
      if (w[i] != kMovW3_1) continue;
      bool masked = false;
      for (int j = std::max(0, i - 3); j < i; j++) masked |= w[j] == kAndX2X0_FF;
      if (!masked) continue;
      for (int j = i + 1; j <= i + 3; j++) {
        if ((w[j] & 0xFC000000u) != 0x94000000u) continue; // bl
        std::int64_t imm = std::int64_t(w[j] & 0x03FFFFFFu);
        if (imm & 0x02000000) imm -= 0x04000000;
        const auto target = std::uintptr_t(std::int64_t(fn) + std::int64_t(j) * 4 + imm * 4);
        if (!inModule(target, lo, hi)) continue;
        char buf[96];
        std::snprintf(buf, sizeof(buf), "raw_brightness=+0x%" PRIxPTR " (getBrightness slot %d)\n", target - lo, slot);
        gReport += buf;
        return reinterpret_cast<RawBrightnessFn>(target);
      }
    }
  }
  why = "这个游戏版本里没找到读光照的函数";
  return nullptr;
}

/** 0 empty (mobs fit), 1 a full opaque block (mobs stand on it, it blocks the view), 2 anything else. */
std::uint8_t lightKind(const BlockInfo *b) {
  if (!b) return 2;
  auto &kinds = gLight.kinds;
  if (auto it = kinds.find(b); it != kinds.end()) return it->second;
  std::string_view n = b->name;
  if (n.starts_with("minecraft:")) n.remove_prefix(10);
  const auto has = [&](std::string_view part) { return n.find(part) != std::string_view::npos; };
  std::uint8_t k = 1;
  if (n == "air" || n == "short_grass" || n == "tall_grass" || n == "fern" || n == "large_fern" ||
      n == "deadbush" || n == "dead_bush" || n == "snow_layer" || n == "vine" || has("flower") ||
      n == "poppy" || n == "dandelion" || n == "red_flower" || n == "yellow_flower" || has("sapling") ||
      has("light_block") || n == "structure_void" || n == "redstone_wire" || has("button") || has("rail") ||
      has("pressure_plate") || n == "lever" || n == "tripwire" || n == "seagrass" || (has("mushroom") && !has("block")))
    k = 0;
  else if (has("glass") || has("leaves") || has("slab") || has("stairs") || has("fence") || has("_wall") ||
           n.ends_with("wall") || has("pane") || has("carpet") || has("torch") || has("lantern") || has("sign") ||
           has("door") || (has("bed") && n != "bedrock") || has("chest") || n == "water" || n == "flowing_water" || n == "lava" ||
           n == "flowing_lava" || has("ice") || n == "farmland" || n == "grass_path" || n == "dirt_path" ||
           n == "ladder" || n == "scaffolding" || has("cake") || has("pot") || has("campfire") || n == "hopper" ||
           n == "barrier" || has("bars") || has("candle") || has("chain") || n == "cactus" || n == "bamboo" ||
           has("head") || has("skull") || has("banner") || n == "slime" || n == "honey_block" ||
           has("piston") || has("anvil") || has("table") || n == "lectern" || n == "beacon" || has("shulker") ||
           n == "bell" || has("cauldron") || n == "composter" || n == "grindstone" || has("dripleaf") ||
           has("amethyst_bud") || n == "amethyst_cluster" || has("coral") || has("kelp") || has("plate"))
    k = 2;
  kinds.emplace(b, k);
  return k;
}

void ensureRawBrightness(std::uintptr_t lo, std::uintptr_t hi) {
  if (gRawSearched) return;
  gRawSearched = true;
  std::string why;
  gRawBrightness = findRawBrightness(lo, hi, why);
  std::lock_guard lock(gMutex);
  gLightProblem = why;
}

// ---- the floor, for the chunk borders ----

constexpr int kSurfaceCallsPerFrame = 3000;

std::atomic_bool gSurfOn{false};
std::atomic_int gSurfRadius{48};
std::shared_ptr<const SurfaceMap> gSurfSnap; // under gMutex

struct SurfaceState {
  bool active = false;
  int cx = 0, cz = 0, r = 0, feet = 0;
  std::vector<std::pair<int, int>> order; // column offsets, nearest ring first
  int orderR = -1;
  std::size_t cursor = 0;
  std::vector<std::int16_t> top; // this pass
  std::shared_ptr<const SurfaceMap> prev;
  int wait = 0;                  // frames before the next pass
} gSurf;

void surfaceFrame(const ReadableMap &map, const float *cameraPos) {
  auto &st = gSurf;
  if (!gSurfOn.load(std::memory_order_relaxed)) {
    if (st.active) {
      st = SurfaceState{};
      std::lock_guard lock(gMutex);
      gSurfSnap.reset();
    }
    return;
  }
  st.active = true;
  if (st.wait > 0) {
    st.wait--;
    return;
  }
  if (st.top.empty()) { // a new pass around the player
    st.r = std::clamp(gSurfRadius.load(), 8, 96);
    st.cx = int(std::floor(cameraPos[0]));
    st.cz = int(std::floor(cameraPos[2]));
    st.feet = int(std::floor(cameraPos[1] - 1.62f + 0.01f));
    if (st.orderR != st.r) {
      st.order.clear();
      for (int ring = 0; ring <= st.r; ring++)
        for (int dz = -ring; dz <= ring; dz++)
          for (int dx = -ring; dx <= ring; dx++)
            if (std::max(std::abs(dx), std::abs(dz)) == ring) st.order.emplace_back(dx, dz);
      st.orderR = st.r;
    }
    const int size = 2 * st.r + 1;
    st.top.assign(std::size_t(size) * std::size_t(size), SurfaceMap::kUnknown);
    st.cursor = 0;
  }
  const int size = 2 * st.r + 1;
  int calls = 0;
  const auto solid = [&](int x, int y, int z) {
    calls++;
    return lightKind(infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(x, y, z)))) != 0;
  };
  const auto idx = [&](int dx, int dz) { return std::size_t(dz + st.r) * std::size_t(size) + std::size_t(dx + st.r); };
  while (calls < kSurfaceCallsPerFrame && st.cursor < st.order.size()) {
    const auto [dx, dz] = st.order[st.cursor++];
    const int x = st.cx + dx, z = st.cz + dz;
    // Where to start looking: this column last time, if near the player's height, else the neighbour on the way
    // from the player, else under the feet.
    int hint = SurfaceMap::kUnknown;
    if (st.prev) {
      const int p = st.prev->at(x, z);
      if (p != SurfaceMap::kUnknown && std::abs(p - st.feet) <= 32) hint = p;
    }
    if (hint == SurfaceMap::kUnknown && (dx || dz)) {
      const int sx = (dx > 0) - (dx < 0), sz = (dz > 0) - (dz < 0);
      hint = st.top[idx(dx - sx, dz - sz)];
    }
    if (hint == SurfaceMap::kUnknown) hint = st.feet - 1;
    hint = std::clamp(hint, -64, 318);
    int found = SurfaceMap::kUnknown;
    if (solid(x, hint, z)) {
      for (int y = hint + 1; y <= std::min(hint + 32, 320); y++)
        if (y == 320 || !solid(x, y, z)) {
          found = y - 1;
          break;
        }
    } else {
      for (int y = hint - 1; y >= std::max(hint - 48, -64); y--)
        if (solid(x, y, z)) {
          found = y;
          break;
        }
    }
    st.top[idx(dx, dz)] = std::int16_t(found);
  }
  if (st.cursor < st.order.size()) return;
  auto snap = std::make_shared<SurfaceMap>();
  snap->minX = st.cx - st.r;
  snap->minZ = st.cz - st.r;
  snap->size = size;
  snap->top = std::move(st.top);
  st.top.clear();
  st.prev = snap;
  st.wait = 8;
  std::lock_guard lock(gMutex);
  gSurfSnap = std::move(snap);
}

// ---- info HUD ----

std::atomic_bool gHudOn{false};
HudReads gHud; // under gMutex

bool targetable(const BlockInfo *b) {
  if (!b) return false;
  std::string_view n = b->name;
  if (n.starts_with("minecraft:")) n.remove_prefix(10);
  return !(n == "air" || n == "water" || n == "flowing_water" || n == "lava" || n == "flowing_lava" ||
           n == "structure_void" || n.find("light_block") != std::string_view::npos);
}

void hudFrame(const ReadableMap &map, const float *pos, const float *fwd, std::uintptr_t lo, std::uintptr_t hi) {
  if (!gHudOn.load(std::memory_order_relaxed)) return;
  HudReads r;
  r.valid = true;
  const double fl = std::sqrt(double(fwd[0]) * fwd[0] + double(fwd[1]) * fwd[1] + double(fwd[2]) * fwd[2]);
  if (fl > 1e-6) {
    for (const auto &c : render::rayCells({pos[0], pos[1], pos[2]}, {fwd[0] / fl, fwd[1] / fl, fwd[2] / fl}, 12.0, 64)) {
      const auto *info = infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(c.x, c.y, c.z)));
      if (!targetable(info)) continue;
      r.target = info;
      r.tx = c.x;
      r.ty = c.y;
      r.tz = c.z;
      break;
    }
  }
  ensureRawBrightness(lo, hi);
  if (gRawBrightness) {
    const BlockPos feet{int(std::floor(pos[0])), int(std::floor(pos[1] - 1.62f + 0.01f)), int(std::floor(pos[2]))};
    const auto block = gRawBrightness(reinterpret_cast<const void *>(gSource), &feet, 15, true);
    const auto both = gRawBrightness(reinterpret_cast<const void *>(gSource), &feet, 0, true);
    if (block <= 15 && both <= 15) {
      r.lightOk = true;
      r.blockLight = block;
      r.skyLight = both > block ? both : 0;
    }
  }
  std::lock_guard lock(gMutex);
  gHud = r;
}

void lightFrame(const ReadableMap &map, const float *cameraPos, std::uintptr_t lo, std::uintptr_t hi) {
  auto &st = gLight;
  if (!gLightOn.load(std::memory_order_relaxed)) {
    if (st.active) {
      st = LightState{};
      std::lock_guard lock(gMutex);
      gLightSnap.reset();
    }
    return;
  }
  st.active = true;
  ensureRawBrightness(lo, hi);
  if (st.grid.empty()) { // a new pass around the player
    const int r = std::clamp(gLightRadius.load(), 2, 32), h = std::clamp(gLightHeight.load(), 2, 24);
    const int px = int(std::floor(cameraPos[0])), pz = int(std::floor(cameraPos[2]));
    const int feet = int(std::floor(cameraPos[1] - 1.62f + 0.01f));
    st.minX = px - r;
    st.minZ = pz - r;
    st.minY = std::max(feet - h, -64);
    st.sx = st.sz = 2 * r + 1;
    st.sy = std::min(feet + h, 319) - st.minY + 1;
    if (st.sy < 2) st.sy = 2;
    st.grid.assign(std::size_t(st.sx) * std::size_t(st.sy) * std::size_t(st.sz), 2);
    st.cursor = 0;
    st.candidates.clear();
    st.lightCursor = 0;
  }
  int calls = 0;
  const std::size_t total = st.grid.size();
  while (calls < kLightCallsPerFrame && st.cursor < total) {
    const std::size_t i = st.cursor++;
    const int x = int(i % std::size_t(st.sx)), z = int(i / std::size_t(st.sx) % std::size_t(st.sz)),
              y = int(i / (std::size_t(st.sx) * std::size_t(st.sz)));
    calls++;
    st.grid[i] = lightKind(infoFor(map, reinterpret_cast<std::uintptr_t>(getBlock(st.minX + x, st.minY + y, st.minZ + z))));
  }
  if (st.cursor < total) return;
  if (st.candidates.empty() && st.lightCursor == 0) {
    const auto at = [&](int x, int y, int z) {
      return st.grid[(std::size_t(y) * std::size_t(st.sz) + std::size_t(z)) * std::size_t(st.sx) + std::size_t(x)];
    };
    for (int y = 1; y < st.sy; y++)
      for (int z = 0; z < st.sz; z++)
        for (int x = 0; x < st.sx; x++)
          if (at(x, y, z) == 0 && at(x, y - 1, z) == 1)
            st.candidates.push_back({st.minX + x, st.minY + y, st.minZ + z, 0, 0});
  }
  while (gRawBrightness && calls < kLightCallsPerFrame && st.lightCursor < st.candidates.size()) {
    auto &c = st.candidates[st.lightCursor++];
    const BlockPos pos{c.x, c.y, c.z};
    const std::uint8_t block = gRawBrightness(reinterpret_cast<const void *>(gSource), &pos, 15, true);
    const std::uint8_t both = gRawBrightness(reinterpret_cast<const void *>(gSource), &pos, 0, true);
    calls += 2;
    if (block > 15 || both > 15) { // not what it should be: stop using it
      gRawBrightness = nullptr;
      std::lock_guard lock(gMutex);
      gLightProblem = "读出来的光照等级不对（游戏版本不支持？）";
      break;
    }
    c.blockLight = block;
    c.skyLight = both > block ? both : 0;
  }
  if (gRawBrightness && st.lightCursor < st.candidates.size()) return;
  auto snap = std::make_shared<LightSnapshot>();
  snap->minX = st.minX;
  snap->minY = st.minY;
  snap->minZ = st.minZ;
  snap->sx = st.sx;
  snap->sy = st.sy;
  snap->sz = st.sz;
  snap->kinds = std::move(st.grid);
  if (gRawBrightness) snap->cells = std::move(st.candidates);
  st.grid.clear();
  st.candidates.clear();
  st.lightCursor = 0;
  std::lock_guard lock(gMutex);
  gLightSnap = std::move(snap);
}

} // namespace

void setHudReads(bool on) {
  gHudOn = on;
  if (!on) {
    std::lock_guard lock(gMutex);
    gHud = {};
  }
}

HudReads hudReads() {
  std::lock_guard lock(gMutex);
  return gHud;
}

void setSurfaceScan(bool on, int radius) {
  gSurfRadius = radius;
  gSurfOn = on;
}

std::shared_ptr<const SurfaceMap> surfaceSnapshot() {
  std::lock_guard lock(gMutex);
  return gSurfSnap;
}

void setLightScan(bool on, int radius, int height) {
  gLightRadius = radius;
  gLightHeight = height;
  gLightOn = on;
}

std::shared_ptr<const LightSnapshot> lightSnapshot() {
  std::lock_guard lock(gMutex);
  return gLightSnap;
}

std::string lightProblem() {
  std::lock_guard lock(gMutex);
  return gLightProblem;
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
                      std::uintptr_t moduleLo, std::uintptr_t moduleHi, const float *cameraPos,
                      const float *cameraForward) {
  if (renderer != gLastRenderer) { // new world: everything is found again
    gLastRenderer = renderer;
    gSource = 0;
    gFramesSinceSearch = 1000;
    gPending.reset();
    gPendingExtra.reset();
    gCursor = 0;
    gLight = LightState{};
    gSurf = SurfaceState{};
    gRawSearched = false;
    gRawBrightness = nullptr;
    std::lock_guard lock(gMutex);
    gSnapshot.reset();
    gExtraSnapshot.reset();
    gLightSnap.reset();
    gSurfSnap.reset();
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
    gLight = LightState{}; // another dimension
    gSurf = SurfaceState{};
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
  lightFrame(map, cameraPos, moduleLo, moduleHi);
  surfaceFrame(map, cameraPos);
  hudFrame(map, cameraPos, cameraForward, moduleLo, moduleHi);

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
