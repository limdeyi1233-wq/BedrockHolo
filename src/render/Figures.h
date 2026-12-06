// Shapes the player places in the world as guides (circles, spheres, domes, planes…), made of whole blocks:
// which block cells a shape covers and the faces of its outside surface, merged into rectangles for drawing.
// Same conventions as Lamium's shapes: centres are block centres, radius tests sample block centres, circles and
// cylinders keep their ring, other shapes are solid and show their outside.
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace lamium::render {

enum class FigureKind { Circle, Cylinder, Sphere, Box, Cone, Frustum, Pyramid, Ellipsoid, Dome, Plane };
inline constexpr int kFigureKindCount = 10;
inline constexpr const char *kFigureKindNames = "圆,圆柱,球,方块,圆锥,圆台,金字塔,椭球,穹顶,平面";

struct Figure {
  std::string name;
  FigureKind kind = FigureKind::Sphere;
  int x = 0, y = 0, z = 0; // the centre block (a plane: its corner block, the lowest coordinates)
  int radius = 4;          // blocks from the centre block's centre
  int height = 1;          // circle-like shapes: layers from the centre block along the axis
  int topRadius = 0;       // frustum: the radius at the far end
  int heightRadius = 0;    // ellipsoid: the radius along the axis (0: as radius)
  int axis = 0;            // 0 upright (Y), 1 along X, 2 along Z
  int width = 8, depth = 8, spacing = 1, plane = 0; // plane: size, grid spacing, 0 flat (XZ), 1 XY, 2 YZ
  int style = 0;           // 0 see-through faces with a block grid, 1 block edges only
  int color = 0;           // index into kFigureColors
  bool visible = true;
  bool follow = false;     // the centre moves with the player
  int dimension = -1;      // -1: every dimension
};

inline constexpr std::uint32_t kFigureColors[] = {0xFF40E8FFu, 0xFFFFE040u, 0xFFFF70C8u,
                                                   0xFFFFFFFFu, 0xFF60FF80u, 0xFFFF5050u}; // 0xAARRGGBB
inline constexpr const char *kFigureColorNames = "青色,黄色,粉色,白色,绿色,红色";
inline constexpr int kFigureColorCount = 6;

/** A rectangle of the surface: the plane `axis` = plane (0 x, 1 y, 2 z), facing + (high) or -, over [u0,u1)×[v0,v1)
 *  on the other two axes in x, y, z order. */
struct FigureQuad {
  std::uint8_t axis = 0;
  bool high = false;
  int plane = 0;
  int u0 = 0, v0 = 0, u1 = 0, v1 = 0;
};

/**
 * The outside of the figure as merged rectangles. Empty with `error` set when it is too big (more than
 * `faceLimit` block faces) or its sizes make no sense.
 */
std::vector<FigureQuad> figureQuads(const Figure &f, std::size_t faceLimit, std::string *error = nullptr);

/** Whether the figure's settings use the field (for the menu): "radius", "height", "topRadius", "heightRadius",
 *  "axis", "plane". */
bool figureUses(FigureKind kind, std::string_view field);

} // namespace lamium::render
