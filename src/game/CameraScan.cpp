#include "game/CameraScan.h"

#include <cmath>
#include <cstring>

namespace lamium::game {

namespace {

constexpr std::size_t kBlockFloats = 16;

bool finite3(const float *v) { return std::isfinite(v[0]) && std::isfinite(v[1]) && std::isfinite(v[2]); }
float dot3(const float *a, const float *b) { return a[0] * b[0] + a[1] * b[1] + a[2] * b[2]; }
bool unit(const float *v) { return finite3(v) && std::fabs(dot3(v, v) - 1.0f) < 0.01f; }

bool plausible(const float *f) {
  const float *r = f, *u = f + 3, *fw = f + 6, *p = f + 9;
  if (!unit(r) || !unit(u) || !unit(fw)) return false;
  if (std::fabs(dot3(r, u)) > 0.01f || std::fabs(dot3(r, fw)) > 0.01f || std::fabs(dot3(u, fw)) > 0.01f) return false;
  if (!finite3(p) || std::fabs(p[0]) > 3.2e7f || std::fabs(p[1]) > 1e5f || std::fabs(p[2]) > 3.2e7f) return false;
  const float aspect = f[12], fov = f[13], zn = f[14], zf = f[15];
  if (!(aspect > 0.2f && aspect < 5.0f)) return false;
  const bool radians = fov > 0.15f && fov < 3.1f;
  const bool degrees = fov > 10.0f && fov < 175.0f;
  if (!radians && !degrees) return false;
  if (!(zn > 1e-5f && zn < 10.0f)) return false;
  if (!(zf > 8.0f && zf < 1e7f && zf > zn)) return false;
  return true;
}

void fill(const float *f, std::size_t offset, CameraBlock &out) {
  out.offset = offset;
  std::memcpy(out.right, f, 12);
  std::memcpy(out.up, f + 3, 12);
  std::memcpy(out.forward, f + 6, 12);
  std::memcpy(out.position, f + 9, 12);
  out.aspect = f[12];
  out.fov = f[13];
  out.zNear = f[14];
  out.zFar = f[15];
}

} // namespace

std::vector<CameraBlock> scanCameraBlocks(const std::uint8_t *mem, std::size_t len) {
  std::vector<CameraBlock> out;
  if (len < kBlockFloats * 4) return out;
  float f[kBlockFloats];
  for (std::size_t off = 0; off + kBlockFloats * 4 <= len; off += 4) {
    std::memcpy(f, mem + off, sizeof(f));
    if (!plausible(f)) continue;
    CameraBlock b;
    fill(f, off, b);
    out.push_back(b);
    off += kBlockFloats * 4 - 4;
  }
  return out;
}

bool readCameraBlock(const std::uint8_t *mem, std::size_t len, std::size_t offset, CameraBlock &out) {
  if (offset + kBlockFloats * 4 > len) return false;
  float f[kBlockFloats];
  std::memcpy(f, mem + offset, sizeof(f));
  if (!plausible(f)) return false;
  fill(f, offset, out);
  return true;
}

} // namespace lamium::game
