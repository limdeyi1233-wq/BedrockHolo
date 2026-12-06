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
constexpr Rgba kOff{150, 150, 150, 255}, kShadow{16, 16, 16, 255}, kNone{0, 0, 0, 255};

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

double dist(const Options &o, double x, double y, double z) {
  const double dx = x - o.eye[0], dy = y - o.eye[1], dz = z - o.eye[2];
  return std::sqrt(dx * dx + dy * dy + dz * dz);
}

void occluders(Builder &b, const PowerSnapshot &l) {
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

/** A number centred on the cell's top. */
void number(Builder &b, const double c[3], const double R[3], const double U[3], int value, double lift, Rgba color) {
  const std::string digits = std::to_string(value);
  constexpr double p = 1.0 / 12;
  const double u0 = 0.5 - (4.0 * double(digits.size()) - 1) * p / 2;
  const auto at = [&](double u, double v, double y, double shiftU, double shiftV, double out[3]) {
    for (int i = 0; i < 3; i++) out[i] = c[i] + R[i] * (u - 0.5 + shiftU) + U[i] * (v - 0.5 + shiftV);
    out[1] = y;
  };
  const double v0 = 0.5 - 2.5 * p, v1 = 0.5 + 2.5 * p;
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

Rgba powerColor(int p) {
  if (p <= 0) return kOff;
  const double t = (p - 1) / 14.0; // orange at 1, light yellow at 15
  return {255, std::uint8_t(120 + 135 * t), std::uint8_t(40 + 100 * t), 255};
}

void powerNumbers(Builder &b, const PowerSnapshot &ps, const Options &o) {
  static constexpr double kUp[4][3] = {{0, 0, 1}, {-1, 0, 0}, {0, 0, -1}, {1, 0, 0}};
  const double *U = kUp[std::clamp(o.facing, 0, 3)];
  const double R[3] = {-U[2], 0, U[0]};
  for (const auto &cell : ps.cells) {
    if (o.hideZero && cell.power == 0) continue;
    const double c[3] = {cell.x + 0.5, cell.y + double(cell.top), cell.z + 0.5};
    const double lift = 0.012 + dist(o, c[0], c[1], c[2]) * 0.0006;
    number(b, c, R, U, cell.power, lift, powerColor(cell.power));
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

std::shared_ptr<HelperMesh> build(const PowerSnapshot *power, const Options &o) {
  if (!power) return nullptr;
  bool any = false;
  for (const auto &c : power->cells) any |= !(o.hideZero && c.power == 0);
  if (!any) return nullptr;
  auto mesh = std::make_shared<HelperMesh>();
  mesh->origin[0] = std::floor(o.eye[0]);
  mesh->origin[1] = 0;
  mesh->origin[2] = std::floor(o.eye[2]);
  mesh->font = font();
  Builder b{*mesh, mesh->origin[0], mesh->origin[1], mesh->origin[2]};
  occluders(b, *power);
  mesh->occluderIndexCount = std::uint32_t(mesh->indices.size());
  powerNumbers(b, *power, o);
  return mesh;
}

} // namespace lamium::game::helpers
