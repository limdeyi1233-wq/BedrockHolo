#include "render/Figures.h"

#include <algorithm>
#include <cmath>
#include <map>
#include <set>
#include <tuple>

namespace lamium::render {

namespace {

constexpr int kMaxRadius = 512, kMaxHeight = 1024, kMaxPlane = 1024;

/** Local frame: the figure's axis becomes Y. Swapping two coordinates is its own inverse. */
struct Frame {
  int axis = 0; // 0 none, 1 swap x and y, 2 swap y and z
  void apply(int c[3]) const {
    if (axis == 1) std::swap(c[0], c[1]);
    else if (axis == 2) std::swap(c[1], c[2]);
  }
  [[nodiscard]] int axisOf(int a) const {
    if (axis == 1 && a != 2) return 1 - a;
    if (axis == 2 && a != 0) return 3 - a;
    return a;
  }
};

/** Filled cells as columns along local Y over a rectangle of (x, z): [lo, hi], empty when lo > hi. */
struct Columns {
  int x0 = 0, z0 = 0, w = 0, d = 0;
  std::vector<std::pair<int, int>> range; // index i * d + k
  [[nodiscard]] std::pair<int, int> at(int i, int k) const {
    if (i < 0 || k < 0 || i >= w || k >= d) return {1, 0};
    return range[std::size_t(i) * std::size_t(d) + std::size_t(k)];
  }
};

bool square(FigureKind k) { return k == FigureKind::Box || k == FigureKind::Pyramid; }

Columns columnsOf(const Figure &f, const int c[3]) {
  Columns col;
  const auto kind = f.kind;
  if (kind == FigureKind::Plane) {
    col.x0 = c[0], col.z0 = c[2], col.w = f.width, col.d = f.depth;
    col.range.assign(std::size_t(col.w) * std::size_t(col.d), {1, 0});
    const int s = std::max(1, f.spacing);
    for (int i = 0; i < col.w; i++)
      for (int k = 0; k < col.d; k++)
        if (s == 1 || i % s == 0 || k % s == 0 || i == col.w - 1 || k == col.d - 1)
          col.range[std::size_t(i) * std::size_t(col.d) + std::size_t(k)] = {c[1], c[1]};
    return col;
  }
  const bool taper = kind == FigureKind::Cone || kind == FigureKind::Frustum || kind == FigureKind::Pyramid;
  const bool round = kind == FigureKind::Sphere || kind == FigureKind::Ellipsoid || kind == FigureKind::Dome;
  const double r = f.radius;
  const double top = kind == FigureKind::Frustum ? f.topRadius : 0.0;
  const int height = kind == FigureKind::Circle ? 1 : std::max(1, f.height);
  const double reach = taper ? std::max(r, top) : r;
  const int span = int(std::floor(reach));
  col.x0 = c[0] - span, col.z0 = c[2] - span, col.w = col.d = 2 * span + 1;
  col.range.assign(std::size_t(col.w) * std::size_t(col.d), {1, 0});
  const double vertical = kind == FigureKind::Ellipsoid && f.heightRadius > 0 ? f.heightRadius : r;
  const int base = c[1];
  for (int i = 0; i < col.w; i++)
    for (int k = 0; k < col.d; k++) {
      const double dx = col.x0 + i - c[0], dz = col.z0 + k - c[2];
      const double dist = square(kind) ? std::max(std::abs(dx), std::abs(dz)) : std::sqrt(dx * dx + dz * dz);
      auto &rg = col.range[std::size_t(i) * std::size_t(col.d) + std::size_t(k)];
      if (dist > reach + 1e-9) continue;
      if (round) {
        const double s = vertical * std::sqrt(std::max(0.0, 1 - (r > 0 ? dist * dist / (r * r) : 0)));
        int lo = int(std::ceil(base - s - 1e-9)), hi = int(std::floor(base + s + 1e-9));
        if (kind == FigureKind::Dome) lo = std::max(lo, base);
        rg = {lo, hi};
      } else if (taper) {
        if (height == 1 || top == r) {
          rg = {base, base + height - 1};
        } else if (top < r) { // narrowing upwards: the further out, the fewer layers
          const double layers = (height - 1) * (dist - r) / (top - r);
          rg = {base, base + std::clamp(int(std::floor(layers + 1e-9)), 0, height - 1)};
        } else { // widening upwards
          const double layers = (height - 1) * (dist - r) / (top - r);
          rg = {base + std::clamp(int(std::ceil(layers - 1e-9)), 0, height - 1), base + height - 1};
        }
      } else {
        rg = {base, base + height - 1};
      }
    }
  if (kind == FigureKind::Circle || kind == FigureKind::Cylinder) { // keep the ring
    auto inside = [&](int i, int k) {
      const auto [lo, hi] = col.at(i, k);
      return lo <= hi;
    };
    std::vector<std::pair<int, int>> ring = col.range;
    for (int i = 0; i < col.w; i++)
      for (int k = 0; k < col.d; k++)
        if (inside(i, k) && inside(i - 1, k) && inside(i + 1, k) && inside(i, k - 1) && inside(i, k + 1))
          ring[std::size_t(i) * std::size_t(col.d) + std::size_t(k)] = {1, 0};
    col.range = std::move(ring);
  }
  return col;
}

using Key = std::tuple<int, bool, int>; // axis, high, plane

} // namespace

bool figureUses(FigureKind kind, std::string_view field) {
  const bool plane = kind == FigureKind::Plane;
  if (field == "radius") return !plane;
  if (field == "height")
    return kind == FigureKind::Cylinder || kind == FigureKind::Box || kind == FigureKind::Cone ||
           kind == FigureKind::Frustum || kind == FigureKind::Pyramid;
  if (field == "topRadius") return kind == FigureKind::Frustum;
  if (field == "heightRadius") return kind == FigureKind::Ellipsoid;
  if (field == "axis") return !plane && kind != FigureKind::Sphere;
  if (field == "plane") return plane;
  return false;
}

std::vector<FigureQuad> figureQuads(const Figure &f, std::size_t faceLimit, std::string *error) {
  const auto fail = [&](const char *why) {
    if (error) *error = why;
    return std::vector<FigureQuad>{};
  };
  if (f.radius < 0 || f.radius > kMaxRadius || f.topRadius < 0 || f.topRadius > kMaxRadius || f.heightRadius < 0 ||
      f.heightRadius > kMaxRadius || f.height < 1 || f.height > kMaxHeight)
    return fail("尺寸超出范围");
  if (f.kind == FigureKind::Plane && (f.width < 1 || f.depth < 1 || f.width > kMaxPlane || f.depth > kMaxPlane))
    return fail("平面尺寸超出范围");
  Frame frame;
  if (f.kind == FigureKind::Plane) frame.axis = f.plane == 1 ? 2 : f.plane == 2 ? 1 : 0;
  else if (f.kind != FigureKind::Sphere) frame.axis = f.axis == 1 ? 1 : f.axis == 2 ? 2 : 0;
  int c[3] = {f.x, f.y, f.z};
  frame.apply(c);
  const Columns col = columnsOf(f, c);

  // Unit faces, in the world frame, grouped by plane.
  std::map<Key, std::set<std::pair<int, int>>> groups; // (v, u) so rows come out in order
  std::size_t count = 0;
  bool tooMany = false;
  const auto add = [&](int x, int y, int z, int localAxis, bool high) {
    if (tooMany) return;
    if (++count > faceLimit) {
      tooMany = true;
      return;
    }
    int cell[3] = {x, y, z};
    frame.apply(cell);
    const int a = frame.axisOf(localAxis);
    const int u = a == 0 ? 1 : 0, v = a == 2 ? 1 : 2;
    groups[{a, high, cell[a] + (high ? 1 : 0)}].insert({cell[v], cell[u]});
  };
  for (int i = 0; i < col.w && !tooMany; i++)
    for (int k = 0; k < col.d && !tooMany; k++) {
      const auto [lo, hi] = col.at(i, k);
      if (lo > hi) continue;
      const int x = col.x0 + i, z = col.z0 + k;
      add(x, hi, z, 1, true);
      add(x, lo, z, 1, false);
      static constexpr int kSides[4][3] = {{1, 0, 0}, {-1, 0, 0}, {0, 1, 2}, {0, -1, 2}}; // di, dk, axis
      for (const auto &sd : kSides) {
        const auto [nlo, nhi] = col.at(i + sd[0], k + sd[1]);
        const bool high = sd[0] + sd[1] > 0;
        for (int y = lo; y <= hi && !tooMany; y++)
          if (nlo > nhi || y < nlo || y > nhi) add(x, y, z, sd[2], high);
      }
    }
  if (tooMany) return fail("太大了（方块面太多）");

  // Merge each plane's unit faces into rectangles: along u, then rows of the same run along v.
  std::vector<FigureQuad> out;
  for (auto &[key, cells] : groups) {
    const auto [a, high, plane] = key;
    while (!cells.empty()) {
      const auto [v0, u0] = *cells.begin();
      int u1 = u0 + 1;
      while (cells.count({v0, u1})) u1++;
      int v1 = v0 + 1;
      for (;; v1++) {
        bool full = true;
        for (int u = u0; u < u1 && full; u++) full = cells.count({v1, u}) != 0;
        if (!full) break;
      }
      for (int v = v0; v < v1; v++)
        for (int u = u0; u < u1; u++) cells.erase({v, u});
      FigureQuad q;
      q.axis = std::uint8_t(a);
      q.high = high;
      q.plane = plane;
      q.u0 = u0, q.u1 = u1, q.v0 = v0, q.v1 = v1;
      out.push_back(q);
    }
  }
  return out;
}

} // namespace lamium::render
