#include "game/Helpers.h"

#include <algorithm>
#include <cmath>

namespace lamium::game::helpers {

namespace {

using ghostgl::HelperMesh;
using ghostgl::HelperVertex;

struct Rect {
  std::uint8_t x0, z0, x1, z1; // in 1/240 of a block, x east, z south (north at the top)
};
struct Glyph {
  int count;
  Rect rects[12];
};
// What the shader pack draws for each power, measured from its shader: the number (3 × 5 pixels of 1/30 block),
// a line, the four bits, a line.
constexpr Glyph kGlyphs[16] = {
    {6, {{108, 92, 132, 100}, {108, 100, 116, 124}, {124, 100, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {96, 146, 144, 148}}},
    {6, {{108, 92, 124, 100}, {116, 100, 124, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {8, {{108, 92, 132, 100}, {124, 100, 132, 108}, {108, 108, 132, 116}, {108, 116, 116, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {120, 140, 132, 144}, {96, 146, 144, 148}}},
    {8, {{108, 92, 132, 100}, {124, 100, 132, 108}, {108, 108, 132, 116}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {120, 140, 144, 144}, {96, 146, 144, 148}}},
    {7, {{108, 92, 116, 108}, {124, 92, 132, 108}, {108, 108, 132, 116}, {124, 116, 132, 132}, {96, 136, 144, 138}, {108, 140, 120, 144}, {96, 146, 144, 148}}},
    {9, {{108, 92, 132, 100}, {108, 100, 116, 108}, {108, 108, 132, 116}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {108, 140, 120, 144}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {9, {{108, 92, 132, 100}, {108, 100, 116, 108}, {108, 108, 132, 116}, {108, 116, 116, 124}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {108, 140, 132, 144}, {96, 146, 144, 148}}},
    {6, {{108, 92, 132, 100}, {108, 100, 116, 104}, {124, 100, 132, 132}, {96, 136, 144, 138}, {108, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{108, 92, 132, 100}, {108, 100, 116, 108}, {124, 100, 132, 108}, {108, 108, 132, 116}, {108, 116, 116, 124}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {96, 146, 144, 148}}},
    {10, {{108, 92, 132, 100}, {108, 100, 116, 108}, {124, 100, 132, 108}, {108, 108, 132, 116}, {124, 116, 132, 124}, {108, 124, 132, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {120, 100, 128, 124}, {136, 100, 144, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {120, 140, 132, 144}, {96, 146, 144, 148}}},
    {9, {{96, 92, 112, 100}, {120, 92, 136, 100}, {104, 100, 112, 124}, {128, 100, 136, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 108, 144}, {120, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {136, 100, 144, 108}, {120, 108, 144, 116}, {120, 116, 128, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 120, 144}, {96, 146, 144, 148}}},
    {11, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {136, 100, 144, 108}, {120, 108, 144, 116}, {136, 116, 144, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 120, 144}, {132, 140, 144, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 128, 108}, {136, 92, 144, 108}, {104, 100, 112, 124}, {120, 108, 144, 116}, {136, 116, 144, 132}, {96, 124, 120, 132}, {96, 136, 144, 138}, {96, 140, 132, 144}, {96, 146, 144, 148}}},
    {10, {{96, 92, 112, 100}, {120, 92, 144, 100}, {104, 100, 112, 124}, {120, 100, 128, 108}, {120, 108, 144, 116}, {136, 116, 144, 124}, {96, 124, 144, 132}, {96, 136, 144, 138}, {96, 140, 144, 144}, {96, 146, 144, 148}}},
};

struct Builder {
  HelperMesh &m;
  double ox, oy, oz;

  void flat(double x0, double z0, double x1, double z1, double y, std::uint8_t shade) {
    const double p[4][3] = {{x0, y, z0}, {x1, y, z0}, {x1, y, z1}, {x0, y, z1}};
    const auto base = std::uint32_t(m.vertices.size());
    for (const auto &q : p) {
      HelperVertex v{};
      v.pos[0] = float(q[0] - ox);
      v.pos[1] = float(q[1] - oy);
      v.pos[2] = float(q[2] - oz);
      v.uv[0] = v.uv[1] = 0.5f;
      v.color[0] = v.color[1] = v.color[2] = shade;
      v.color[3] = 255;
      m.vertices.push_back(v);
    }
    for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
  }

  void wallX(double x, double z0, double z1, double y0, double y1) {
    const double p[4][3] = {{x, y0, z0}, {x, y0, z1}, {x, y1, z1}, {x, y1, z0}};
    put(p);
  }
  void wallZ(double z, double x0, double x1, double y0, double y1) {
    const double p[4][3] = {{x0, y0, z}, {x1, y0, z}, {x1, y1, z}, {x0, y1, z}};
    put(p);
  }
  void put(const double p[4][3]) {
    const auto base = std::uint32_t(m.vertices.size());
    for (int i = 0; i < 4; i++) {
      HelperVertex v{};
      v.pos[0] = float(p[i][0] - ox);
      v.pos[1] = float(p[i][1] - oy);
      v.pos[2] = float(p[i][2] - oz);
      v.uv[0] = v.uv[1] = 0.5f;
      v.color[3] = 255;
      m.vertices.push_back(v);
    }
    for (std::uint32_t i : {0u, 1u, 2u, 0u, 2u, 3u}) m.indices.push_back(base + i);
  }
};

/** The full blocks' faces that can be seen: they hide the numbers behind them. */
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
          if (d[1] == 1) b.flat(wx, wz, wx + 1, wz + 1, wy + 1, 0);
          else if (d[1] == -1) b.flat(wx, wz, wx + 1, wz + 1, wy, 0);
          else if (d[0] != 0) b.wallX(d[0] > 0 ? wx + 1 : wx, wz, wz + 1, wy, wy + 1);
          else b.wallZ(d[2] > 0 ? wz + 1 : wz, wx, wx + 1, wy, wy + 1);
        }
      }
}

} // namespace

std::shared_ptr<const ghostgl::Atlas> font() {
  static const auto atlas = [] {
    auto a = std::make_shared<ghostgl::Atlas>();
    a->width = a->height = a->tile = 4;
    a->rgba.assign(4 * 4 * 4, 255);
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
  for (const auto &c : power->cells) {
    if (o.hideZero && c.power == 0) continue;
    const double dx = c.x + 0.5 - o.eye[0], dy = c.y - o.eye[1], dz = c.z + 0.5 - o.eye[2];
    const double y = c.y + double(c.top) + 0.02 + std::sqrt(dx * dx + dy * dy + dz * dz) * 0.0006;
    const auto &g = kGlyphs[std::min<int>(c.power, 15)];
    for (int i = 0; i < g.count; i++) {
      const auto &r = g.rects[i];
      b.flat(c.x + r.x0 / 240.0, c.z + r.z0 / 240.0, c.x + r.x1 / 240.0, c.z + r.z1 / 240.0, y, 255);
    }
  }
  return mesh;
}

} // namespace lamium::game::helpers
