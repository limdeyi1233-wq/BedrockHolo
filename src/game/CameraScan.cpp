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

bool basisAt(const float *f, bool allowAxes) {
  const float *r = f, *u = f + 3, *fw = f + 6, *p = f + 9;
  auto un = [](const float *v) { return finite3(v) && std::fabs(dot3(v, v) - 1.0f) < 0.01f; };
  if (!un(r) || !un(u) || !un(fw)) return false;
  if (std::fabs(dot3(r, u)) > 0.01f || std::fabs(dot3(r, fw)) > 0.01f || std::fabs(dot3(u, fw)) > 0.01f) return false;
  if (!finite3(p) || std::fabs(p[0]) > 3.2e7f || std::fabs(p[1]) > 1e5f || std::fabs(p[2]) > 3.2e7f) return false;
  if (p[0] == 0.0f && p[1] == 0.0f && p[2] == 0.0f) return false; // a bare rotation, not a camera
  if (!allowAxes) {
    auto axis = [](const float *v) { return std::fabs(std::fabs(v[0]) + std::fabs(v[1]) + std::fabs(v[2]) - 1.0f) < 1e-6f; };
    if (axis(r) && axis(u) && axis(fw)) return false;
  }
  return true;
}

void fillBasis(const float *f, std::size_t offset, CameraBlock &out) {
  out.offset = offset;
  std::memcpy(out.right, f, 12);
  std::memcpy(out.up, f + 3, 12);
  std::memcpy(out.forward, f + 6, 12);
  std::memcpy(out.position, f + 9, 12);
  out.aspect = out.fov = out.zNear = out.zFar = 0;
}

bool zero(float v) { return std::fabs(v) < 1e-6f; }

bool projectionAt(const float *m, ProjectionInfo &out) {
  // Column-major OpenGL: m[0]=f/aspect, m[5]=f, m[10], m[11]=+-1, m[14]; m[8], m[9] may hold a jitter.
  // Row-major has m[11] and m[14] swapped (and the jitter in m[2], m[6]).
  if (!zero(m[1]) || !zero(m[3]) || !zero(m[4]) || !zero(m[7]) || !zero(m[12]) || !zero(m[13]) || !zero(m[15]))
    return false;
  const bool colMajor = std::fabs(std::fabs(m[11]) - 1.0f) < 1e-5f && !zero(m[14]);
  const bool rowMajor = std::fabs(std::fabs(m[14]) - 1.0f) < 1e-5f && !zero(m[11]);
  if (!colMajor && !rowMajor) return false;
  const float jx = colMajor ? m[8] : m[2], jy = colMajor ? m[9] : m[6];
  const float other1 = colMajor ? m[2] : m[8], other2 = colMajor ? m[6] : m[9];
  if (!zero(other1) || !zero(other2) || std::fabs(jx) > 0.05f || std::fabs(jy) > 0.05f) return false;
  if (!std::isfinite(m[0]) || !std::isfinite(m[5]) || !std::isfinite(m[10])) return false;
  if (!(m[5] > 0.2f && m[5] < 12.0f) || !(m[0] > 0.05f && m[0] < 12.0f)) return false;
  const float aspect = m[5] / m[0];
  if (!(aspect > 0.2f && aspect < 5.0f)) return false;
  out.fovY = 2.0f * std::atan(1.0f / m[5]);
  out.aspect = aspect;
  return true;
}

} // namespace

std::vector<CameraBlock> scanCameraBases(const std::uint8_t *mem, std::size_t len, std::size_t maxResults) {
  std::vector<CameraBlock> out;
  float f[12];
  for (std::size_t off = 0; off + sizeof(f) <= len && out.size() < maxResults; off += 4) {
    std::memcpy(f, mem + off, sizeof(f));
    if (!basisAt(f, false)) continue;
    CameraBlock b;
    fillBasis(f, off, b);
    out.push_back(b);
    off += sizeof(f) - 4;
  }
  return out;
}

bool readCameraBasis(const std::uint8_t *mem, std::size_t len, std::size_t offset, CameraBlock &out) {
  if (offset + 48 > len) return false;
  float f[12];
  std::memcpy(f, mem + offset, sizeof(f));
  if (!basisAt(f, true)) return false;
  fillBasis(f, offset, out);
  return true;
}

std::vector<ProjectionInfo> scanProjectionMatrices(const std::uint8_t *mem, std::size_t len, std::size_t maxResults) {
  std::vector<ProjectionInfo> out;
  float m[16];
  for (std::size_t off = 0; off + sizeof(m) <= len && out.size() < maxResults; off += 4) {
    std::memcpy(m, mem + off, sizeof(m));
    ProjectionInfo p;
    if (!projectionAt(m, p)) continue;
    p.offset = off;
    out.push_back(p);
    off += sizeof(m) - 4;
  }
  return out;
}

bool readProjectionMatrix(const std::uint8_t *mem, std::size_t len, std::size_t offset, ProjectionInfo &out) {
  if (offset + 64 > len) return false;
  float m[16];
  std::memcpy(m, mem + offset, sizeof(m));
  if (!projectionAt(m, out)) return false;
  out.offset = offset;
  return true;
}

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

std::vector<std::size_t> scanOrthonormalTriples(const std::uint8_t *mem, std::size_t len, std::size_t maxResults) {
  std::vector<std::size_t> out;
  float f[9];
  for (std::size_t off = 0; off + sizeof(f) <= len && out.size() < maxResults; off += 4) {
    std::memcpy(f, mem + off, sizeof(f));
    const float *a = f, *b = f + 3, *c = f + 6;
    auto u = [](const float *v) { return finite3(v) && std::fabs(dot3(v, v) - 1.0f) < 0.02f; };
    if (!u(a) || !u(b) || !u(c)) continue;
    if (std::fabs(dot3(a, b)) > 0.02f || std::fabs(dot3(a, c)) > 0.02f || std::fabs(dot3(b, c)) > 0.02f) continue;
    // Skip the trivial identity basis (unit axes), common in unused matrices.
    auto axis = [](const float *v) { return std::fabs(std::fabs(v[0]) + std::fabs(v[1]) + std::fabs(v[2]) - 1.0f) < 1e-6f; };
    if (axis(a) && axis(b) && axis(c)) continue;
    out.push_back(off);
    off += sizeof(f) - 4;
  }
  return out;
}

std::vector<std::size_t> scanRotationMatrices(const std::uint8_t *mem, std::size_t len, std::size_t maxResults) {
  std::vector<std::size_t> out;
  float m[16];
  for (std::size_t off = 0; off + sizeof(m) <= len && out.size() < maxResults; off += 4) {
    std::memcpy(m, mem + off, sizeof(m));
    // Column-major: columns at 0, 4, 8; translation at 12..14; m[3], m[7], m[11] == 0, m[15] == 1.
    if (m[15] != 1.0f || m[3] != 0.0f || m[7] != 0.0f || m[11] != 0.0f) continue;
    const float *a = m, *b = m + 4, *c = m + 8;
    auto u = [](const float *v) { return finite3(v) && std::fabs(dot3(v, v) - 1.0f) < 0.02f; };
    if (!u(a) || !u(b) || !u(c) || !finite3(m + 12)) continue;
    if (std::fabs(dot3(a, b)) > 0.02f || std::fabs(dot3(a, c)) > 0.02f || std::fabs(dot3(b, c)) > 0.02f) continue;
    auto axis = [](const float *v) { return std::fabs(std::fabs(v[0]) + std::fabs(v[1]) + std::fabs(v[2]) - 1.0f) < 1e-6f; };
    if (axis(a) && axis(b) && axis(c)) continue; // identity-like
    out.push_back(off);
    off += sizeof(m) - 4;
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
