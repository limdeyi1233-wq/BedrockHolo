#include "game/Helpers.h"

#include <algorithm>
#include <cmath>
#include <string>

namespace lamium::game::helpers {

namespace {

using ghostgl::HelperMesh;
using ghostgl::HelperVertex;

constexpr int kFontW = 64, kFontH = 8;
// 3 × 5 digits, rows top to bottom, bit 2 the left pixel.
constexpr std::uint8_t kDigits[10][5] = {
    {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
    {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 1, 1, 1}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
};
constexpr float kSolidU = 60.0f / kFontW, kSolidV = 4.0f / kFontH;

struct Rgba {
  std::uint8_t r, g, b, a;
};
constexpr Rgba kLine{70, 140, 255, 255}, kBlockDark{255, 48, 48, 255}, kBlockLit{255, 190, 40, 255},
    kSky{60, 255, 60, 255}, kShadow{16, 16, 16, 255}, kNone{0, 0, 0, 255};

struct Builder {
  HelperMesh &m;
  double ox, oy, oz;

  void quad(const double p[4][3], const float uv[4][2], Rgba c) {
    const auto base = std::uint32_t(m.vertices.size());
    for (int i = 0; i < 4; i++) {
      HelperVertex v{};
      v.pos[0] = float(p[i][0] - ox);
      v.pos[1] = float(p[i][1] - oy);
      v.pos[2] = float(p[i][2] - oz);
      v.uv[0] = uv[i][0];
      v.uv[1] = uv[i][1];
      v.color[0] = c.r, v.color[1] = c.g, v.color[2] = c.b, v.color[3] = c.a;
      m.vertices.push_back(v);
    }
    for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
  }

  void solidQuad(const double p[4][3], Rgba c) {
    static constexpr float uv[4][2] = {{kSolidU, kSolidV}, {kSolidU, kSolidV}, {kSolidU, kSolidV}, {kSolidU, kSolidV}};
    quad(p, uv, c);
  }

  /** A flat rectangle at height y from (x0, z0) to (x1, z1). */
  void flat(double x0, double z0, double x1, double z1, double y, Rgba c) {
    const double p[4][3] = {{x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}};
    solidQuad(p, c);
  }

  /** An upright rectangle in the plane x = const (alongX false) or z = const. */
  void wallX(double x, double z0, double z1, double y0, double y1, Rgba c) {
    const double p[4][3] = {{x, y0, z0}, {x, y0, z1}, {x, y1, z1}, {x, y1, z0}};
    solidQuad(p, c);
  }
  void wallZ(double z, double x0, double x1, double y0, double y1, Rgba c) {
    const double p[4][3] = {{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}};
    solidQuad(p, c);
  }
};

int floorMod16(int v) { return ((v % 16) + 16) % 16; }

double dist(const Options &o, double x, double y, double z) {
  const double dx = x - o.eye[0], dy = y - o.eye[1], dz = z - o.eye[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void occludersFromLight(Builder &b, const LightSnapshot &l) {
  static constexpr int kDirs[6][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 0}, {0, -1, 0}, {0, 0, 1}, {0, 0, -1}};
  for (int y = 0; y < l.sy; y++)
    for (int z = 0; z < l.sz; z++)
      for (int x = 0; x < l.sx; x++) {
        const int wx = l.minX + x, wy = l.minY + y, wz = l.minZ + z;
        if (l.kindAt(wx, wy, wz) != 1) continue;
        for (const auto &d : kDirs) {
          const int k = l.kindAt(wx + d[0], wy + d[1], wz + d[2]);
          if (k == 1 || k < 0) continue; // hidden, or not known
          if (d[1] == 1) b.flat(wx, wz, wx + 1, wz + 1, wy + 1, kNone);
          else if (d[1] == -1) b.flat(wx, wz, wx + 1, wz + 1, wy, kNone);
          else if (d[0] != 0) b.wallX(d[0] > 0 ? wx + 1 : wx, wz, wz + 1, wy, wy + 1, kNone);
          else b.wallZ(d[2] > 0 ? wz + 1 : wz, wx, wx + 1, wy, wy + 1, kNone);
        }
      }
}

void occludersFromSurface(Builder &b, const SurfaceMap &s) {
  constexpr int kU = SurfaceMap::kUnknown;
  for (int z = 0; z < s.size; z++) {
    // Tops, runs of the same height in one quad.
    for (int x = 0; x < s.size;) {
      const int t = s.top[std::size_t(z) * std::size_t(s.size) + std::size_t(x)];
      int e = x + 1;
      while (e < s.size && s.top[std::size_t(z) * std::size_t(s.size) + std::size_t(e)] == t) e++;
      if (t != kU) b.flat(s.minX + x, s.minZ + z, s.minX + e, s.minZ + z + 1, t + 1, kNone);
      x = e;
    }
    // Sides down to a lower neighbour.
    for (int x = 0; x < s.size; x++) {
      const int wx = s.minX + x, wz = s.minZ + z, t = s.at(wx, wz);
      if (t == kU) continue;
      const int nx1 = s.at(wx + 1, wz), nx0 = s.at(wx - 1, wz), nz1 = s.at(wx, wz + 1), nz0 = s.at(wx, wz - 1);
      if (nx1 != kU && nx1 < t) b.wallX(wx + 1, wz, wz + 1, nx1 + 1, t + 1, kNone);
      if (nx0 != kU && nx0 < t) b.wallX(wx, wz, wz + 1, nx0 + 1, t + 1, kNone);
      if (nz1 != kU && nz1 < t) b.wallZ(wz + 1, wx, wx + 1, nz1 + 1, t + 1, kNone);
      if (nz0 != kU && nz0 < t) b.wallZ(wz, wx, wx + 1, nz0 + 1, t + 1, kNone);
    }
  }
}

void chunkLines(Builder &b, const SurfaceMap &s, const Options &o) {
  constexpr int kU = SurfaceMap::kUnknown;
  for (int z = 0; z < s.size; z++)
    for (int x = 0; x < s.size; x++) {
      const int wx = s.minX + x, wz = s.minZ + z, t = s.at(wx, wz);
      if (t == kU) continue;
      const int mx = floorMod16(wx), mz = floorMod16(wz);
      if (mx != 0 && mx != 15 && mz != 0 && mz != 15) continue;
      const double d = dist(o, wx + 0.5, t + 1, wz + 0.5);
      const double w = std::clamp(0.0625 + d * 0.0015, 0.0625, 0.2), lift = 0.008 + d * 0.0006, y = t + 1 + lift;
      // Along z (a border between x columns).
      if (mx == 0 || mx == 15) {
        const double x0 = mx == 0 ? wx : wx + 1 - w, x1 = mx == 0 ? wx + w : wx + 1;
        b.flat(x0, wz, x1, wz + 1, y, kLine);
        const int n = s.at(wx, wz + 1);
        if (n != kU && n != t)
          b.wallZ(n < t ? wz + 1 + lift : wz + 1 - lift, x0, x1, std::min(t, n) + 1, std::max(t, n) + 1 + lift, kLine);
      }
      // Along x.
      if (mz == 0 || mz == 15) {
        const double z0 = mz == 0 ? wz : wz + 1 - w, z1 = mz == 0 ? wz + w : wz + 1;
        b.flat(wx, z0, wx + 1, z1, y, kLine);
        const int n = s.at(wx + 1, wz);
        if (n != kU && n != t)
          b.wallX(n < t ? wx + 1 + lift : wx + 1 - lift, z0, z1, std::min(t, n) + 1, std::max(t, n) + 1 + lift, kLine);
      }
    }
}

void number(Builder &b, const double c[3], const double R[3], const double U[3], int value, double u0, double lift,
            Rgba color) {
  const std::string digits = std::to_string(value);
  constexpr double p = 1.0 / 16;
  const auto at = [&](double u, double v, double y, double shiftU, double shiftV, double out[3]) {
    for (int i = 0; i < 3; i++) out[i] = c[i] + R[i] * (u - 0.5 + shiftU) + U[i] * (v - 0.5 + shiftV);
    out[1] = y;
  };
  const double v0 = 5.5 * p, v1 = 10.5 * p;
  for (int pass = 0; pass < 2; pass++) { // a shadow, then the digits
    const bool shadow = pass == 0;
    const double su = shadow ? 0.5 * p : 0, sv = shadow ? -0.5 * p : 0, y = c[1] + (shadow ? lift * 0.6 : lift);
    double u = u0;
    for (char ch : digits) {
      const int dgt = ch - '0';
      const float tu0 = float(4 * dgt) / kFontW, tu1 = float(4 * dgt + 3) / kFontW, tv1 = 5.0f / kFontH;
      double q[4][3];
      at(u, v0, y, su, sv, q[0]);
      at(u + 3 * p, v0, y, su, sv, q[1]);
      at(u + 3 * p, v1, y, su, sv, q[2]);
      at(u, v1, y, su, sv, q[3]);
      const float uv[4][2] = {{tu0, tv1}, {tu1, tv1}, {tu1, 0}, {tu0, 0}};
      b.quad(q, uv, shadow ? kShadow : color);
      u += 4 * p;
    }
  }
}

void lightNumbers(Builder &b, const LightSnapshot &l, const Options &o) {
  static constexpr double kUp[4][3] = {{0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {1, 0, 0}};
  const double *U = kUp[std::clamp(o.facing, 0, 3)];
  const double R[3] = {-U[2], 0, U[0]};
  constexpr double p = 1.0 / 16;
  for (const auto &cell : l.cells) {
    const double c[3] = {cell.x + 0.5, double(cell.y), cell.z + 0.5};
    const double lift = 0.012 + dist(o, c[0], c[1], c[2]) * 0.0006;
    const auto width = [](int v) { return v >= 10 ? 7.0 : 3.0; };
    const Rgba bc = cell.blockLight == 0 ? kBlockDark : kBlockLit;
    if (o.skyLight) {
      number(b, c, R, U, cell.blockLight, (8 - width(cell.blockLight)) / 2 * p, lift, bc);
      number(b, c, R, U, cell.skyLight, (8 + (8 - width(cell.skyLight)) / 2) * p, lift, kSky);
    } else {
      number(b, c, R, U, cell.blockLight, (16 - width(cell.blockLight)) / 2 * p, lift, bc);
    }
  }
}

} // namespace

int facingOf(double fx, double fz) {
  if (std::abs(fx) > std::abs(fz)) return fx > 0 ? 3 : 1;
  return fz > 0 ? 0 : 2;
}

std::shared_ptr<const ghostgl::Atlas> font() {
  static const auto atlas = [] {
    auto a = std::make_shared<ghostgl::Atlas>();
    a->width = kFontW;
    a->height = kFontH;
    a->tile = kFontH;
    a->rgba.assign(std::size_t(kFontW) * kFontH * 4, 0);
    const auto set = [&](int x, int y) {
      auto *px = &a->rgba[(std::size_t(y) * kFontW + std::size_t(x)) * 4];
      px[0] = px[1] = px[2] = px[3] = 255;
    };
    for (int d = 0; d < 10; d++)
      for (int row = 0; row < 5; row++)
        for (int col = 0; col < 3; col++)
          if (kDigits[d][row] & (4 >> col)) set(4 * d + col, row);
    for (int y = 0; y < kFontH; y++)
      for (int x = 56; x < 64; x++) set(x, y);
    return std::shared_ptr<const ghostgl::Atlas>(a);
  }();
  return atlas;
}

std::shared_ptr<HelperMesh> build(const LightSnapshot *light, const SurfaceMap *surface, const Options &o) {
  const bool lines = o.chunkBorders && surface && surface->size > 0;
  const bool numbers = o.lightNumbers && light && !light->cells.empty();
  if (!lines && !numbers) return nullptr;
  auto mesh = std::make_shared<HelperMesh>();
  mesh->origin[0] = std::floor(o.eye[0]);
  mesh->origin[1] = 0;
  mesh->origin[2] = std::floor(o.eye[2]);
  mesh->font = font();
  Builder b{*mesh, mesh->origin[0], mesh->origin[1], mesh->origin[2]};
  if (surface) occludersFromSurface(b, *surface);
  if (light) occludersFromLight(b, *light);
  mesh->occluderIndexCount = std::uint32_t(mesh->indices.size());
  if (lines) chunkLines(b, *surface, o);
  if (numbers) lightNumbers(b, *light, o);
  if (mesh->indices.size() == mesh->occluderIndexCount) return nullptr;
  return mesh;
}

} // namespace lamium::game::helpers
