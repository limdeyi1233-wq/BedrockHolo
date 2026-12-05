#include "game/CameraProbe.h"

#include <atomic>
#include <cinttypes>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <fstream>
#include <mutex>
#include <vector>

#include <pl/memory/Hook.hpp>

#include "game/CameraScan.h"
#include "game/GameModule.h"

namespace lamium::game {

namespace {

// LevelRendererPlayer primary vtable slots (Itanium ABI: two destructor slots first).
constexpr std::size_t kSlotGetCameraType = 2; // returns a constant
constexpr std::size_t kSlotFrameUpdate = 8;
constexpr std::size_t kScanBytes = 0x8000;

using FrameUpdateFn = void (*)(void *self, void *ctx);

std::mutex gMutex;
FrameUpdateFn gOriginal = nullptr;
bool gInstalled = false;
std::string gStatus = "等待游戏加载";
std::uintptr_t gModuleBase = 0, gVtable = 0, gTarget = 0;

// Written on the render thread, read elsewhere under gMutex.
void *gSelf = nullptr;
std::size_t gRegionLen = 0;       // readable bytes from gSelf
std::size_t gCameraOffset = SIZE_MAX;
std::vector<CameraBlock> gCandidates;
CameraState gCamera;
std::uint64_t gFrames = 0;
std::uint64_t gLastScanFrame = 0;
std::vector<std::string> gDiagnostics;

void buildDiagnostics(const std::uint8_t *mem, std::size_t len) {
  gDiagnostics.clear();
  char buf[256];
  auto triples = scanOrthonormalTriples(mem, len, 6);
  auto mats = scanRotationMatrices(mem, len, 4);
  std::snprintf(buf, sizeof(buf), "诊断：对象 %p，可读 %zu 字节，正交向量组 %zu 个，旋转矩阵 %zu 个", static_cast<const void *>(mem), len,
                triples.size(), mats.size());
  gDiagnostics.emplace_back(buf);
  for (auto off : triples) {
    float f[13]{};
    std::memcpy(f, mem + off, std::min(sizeof(f), len - off));
    std::snprintf(buf, sizeof(buf), "+%04zx  %.2f %.2f %.2f | %.2f %.2f %.2f | %.2f %.2f %.2f | %.2f %.2f %.2f %.3f", off,
                  f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7], f[8], f[9], f[10], f[11], f[12]);
    gDiagnostics.emplace_back(buf);
  }
  for (auto off : mats) {
    float m[16];
    std::memcpy(m, mem + off, sizeof(m));
    std::snprintf(buf, sizeof(buf), "M+%04zx  %.2f %.2f %.2f | %.2f %.2f %.2f | %.2f %.2f %.2f | T %.2f %.2f %.2f", off, m[0],
                  m[1], m[2], m[4], m[5], m[6], m[8], m[9], m[10], m[12], m[13], m[14]);
    gDiagnostics.emplace_back(buf);
  }
}

/**
 * Readable bytes from addr up to `want`, using /proc/self/maps.
 * Android heap pointers carry a tag in the top byte (TBI / MTE); /proc/self/maps lists untagged addresses.
 */
std::size_t readableFrom(std::uintptr_t addr, std::size_t want) {
  addr &= 0x00FFFFFFFFFFFFFFull;
  FILE *f = std::fopen("/proc/self/maps", "re");
  if (!f) return 0;
  char line[512];
  std::size_t total = 0;
  std::uintptr_t cursor = addr;
  while (std::fgets(line, sizeof(line), f)) {
    std::uintptr_t lo = 0, hi = 0;
    char perms[5] = {};
    if (std::sscanf(line, "%" SCNxPTR "-%" SCNxPTR " %4s", &lo, &hi, perms) != 3) continue;
    if (cursor < lo || cursor >= hi) continue;
    if (perms[0] != 'r') break;
    total += hi - cursor;
    cursor = hi;
    if (total >= want) break;
  }
  std::fclose(f);
  return std::min(total, want);
}

void onFrame(void *self) {
  std::lock_guard lock(gMutex);
  gFrames++;
  if (self != gSelf) {
    gSelf = self;
    gRegionLen = readableFrom(reinterpret_cast<std::uintptr_t>(self), kScanBytes);
    gCameraOffset = SIZE_MAX;
    gLastScanFrame = 0;
  }
  const auto *mem = static_cast<const std::uint8_t *>(self);
  CameraBlock b;
  if (gCameraOffset != SIZE_MAX && readCameraBlock(mem, gRegionLen, gCameraOffset, b)) {
    // fall through to publish
  } else {
    if (gFrames - gLastScanFrame < 30 && gLastScanFrame != 0) {
      gCamera.valid = false;
      return;
    }
    gLastScanFrame = gFrames;
    gCandidates = scanCameraBlocks(mem, gRegionLen);
    if (gCandidates.empty()) {
      gCamera.valid = false;
      buildDiagnostics(mem, gRegionLen);
      return;
    }
    gDiagnostics.clear();
    b = gCandidates.front();
    gCameraOffset = b.offset;
  }
  gCamera.valid = true;
  std::memcpy(gCamera.position, b.position, 12);
  std::memcpy(gCamera.right, b.right, 12);
  std::memcpy(gCamera.up, b.up, 12);
  std::memcpy(gCamera.forward, b.forward, 12);
  gCamera.aspect = b.aspect;
  gCamera.fov = b.fov;
  gCamera.zNear = b.zNear;
  gCamera.zFar = b.zFar;
  gCamera.frame = gFrames;
}

void frameUpdateDetour(void *self, void *ctx) {
  gOriginal(self, ctx);
  onFrame(self);
}

} // namespace

bool installCameraProbe(std::string &status) {
  std::lock_guard lock(gMutex);
  if (gInstalled) {
    status = gStatus;
    return true;
  }
  auto mod = GameModule::find();
  if (!mod) {
    status = gStatus = "等待游戏加载";
    return false;
  }
  gModuleBase = mod->base();
  gVtable = mod->findVtable("LevelRendererPlayer");
  if (!gVtable) {
    status = gStatus = "找不到 LevelRendererPlayer（游戏版本不支持？）";
    return false;
  }
  const auto slot = [&](std::size_t i) { return *reinterpret_cast<const std::uintptr_t *>(gVtable + i * 8); };
  // Sanity check: getCameraType is `mov w0, #imm; ret`.
  const auto *ct = reinterpret_cast<const std::uint32_t *>(slot(kSlotGetCameraType));
  if (!mod->isCode(slot(kSlotGetCameraType)) || (ct[0] & 0xFFE0001Fu) != 0x52800000u || ct[1] != 0xD65F03C0u) {
    status = gStatus = "虚函数表和预期不一致（游戏版本不支持？）";
    return false;
  }
  gTarget = slot(kSlotFrameUpdate);
  if (!mod->isCode(gTarget)) {
    status = gStatus = "frameUpdate 地址无效";
    return false;
  }
  void *orig = nullptr;
  if (pl::memory::hook(reinterpret_cast<void *>(gTarget), reinterpret_cast<void *>(&frameUpdateDetour), &orig) != 0 ||
      !orig) {
    status = gStatus = "挂钩失败";
    return false;
  }
  gOriginal = reinterpret_cast<FrameUpdateFn>(orig);
  gInstalled = true;
  status = gStatus = "已挂钩，等待进入世界";
  return true;
}

CameraState latestCamera() {
  std::lock_guard lock(gMutex);
  return gCamera;
}

std::string cameraProbeStatus() {
  std::lock_guard lock(gMutex);
  if (!gInstalled) return gStatus;
  if (!gSelf) return "已挂钩，等待进入世界";
  if (!gCamera.valid) return "已进入世界，但没找到相机数据（请导出调试数据）";
  char buf[160];
  std::snprintf(buf, sizeof(buf), "相机 +0x%zx  帧 %" PRIu64 "  FOV %.3f  宽高比 %.3f", gCameraOffset, gFrames,
                gCamera.fov, gCamera.aspect);
  return buf;
}

std::vector<std::string> cameraProbeDiagnostics() {
  std::lock_guard lock(gMutex);
  return gDiagnostics;
}

bool dumpCameraProbe(const std::filesystem::path &file, std::string &error) {
  std::vector<std::uint8_t> copy;
  std::string header;
  {
    std::lock_guard lock(gMutex);
    char buf[512];
    std::snprintf(buf, sizeof(buf),
                  "module_base=0x%" PRIxPTR "\nvtable=0x%" PRIxPTR " (+0x%" PRIxPTR ")\nframeUpdate=0x%" PRIxPTR
                  " (+0x%" PRIxPTR ")\nself=%p\nregion=0x%zx\nframes=%" PRIu64 "\ncamera_offset=0x%zx\n",
                  gModuleBase, gVtable, gVtable - gModuleBase, gTarget, gTarget - gModuleBase, gSelf, gRegionLen,
                  gFrames, gCameraOffset == SIZE_MAX ? std::size_t(0) : gCameraOffset);
    header = buf;
    for (const auto &c : gCandidates) {
      std::snprintf(buf, sizeof(buf),
                    "candidate +0x%zx right=(%.4f %.4f %.4f) up=(%.4f %.4f %.4f) fwd=(%.4f %.4f %.4f) "
                    "pos=(%.3f %.3f %.3f) aspect=%.4f fov=%.4f near=%.4f far=%.1f\n",
                    c.offset, c.right[0], c.right[1], c.right[2], c.up[0], c.up[1], c.up[2], c.forward[0],
                    c.forward[1], c.forward[2], c.position[0], c.position[1], c.position[2], c.aspect, c.fov, c.zNear,
                    c.zFar);
      header += buf;
    }
    if (!gSelf) {
      error = "还没进入世界";
      return false;
    }
    copy.assign(static_cast<const std::uint8_t *>(gSelf), static_cast<const std::uint8_t *>(gSelf) + gRegionLen);
  }
  std::error_code ec;
  std::filesystem::create_directories(file.parent_path(), ec);
  std::ofstream out(file, std::ios::trunc);
  if (!out) {
    error = "无法写入 " + file.string();
    return false;
  }
  out << header << "\n# offset: 4 floats | 2 qwords\n";
  char line[256];
  for (std::size_t off = 0; off + 16 <= copy.size(); off += 16) {
    float f[4];
    std::uint64_t q[2];
    std::memcpy(f, copy.data() + off, 16);
    std::memcpy(q, copy.data() + off, 16);
    std::snprintf(line, sizeof(line), "%05zx: %14.5g %14.5g %14.5g %14.5g | %016" PRIx64 " %016" PRIx64 "\n", off, f[0],
                  f[1], f[2], f[3], q[0], q[1]);
    out << line;
  }
  return bool(out);
}

} // namespace lamium::game
