// The shape of a block for the see-through ghost blocks: slabs, stairs, rails, plants… as textured quads.
#pragma once

#include <functional>
#include <string_view>
#include <vector>

#include "render/Projection.h"
#include "schematic/McStructure.h"

namespace lamium::render {

/** Which of the block's textures a quad shows (blocks.json up / down / side). */
enum class TexFace { Up, Down, Side };

/**
 * A parallelogram in the cell (0..1 on each axis, min corner at 0): corner o, edges u and v. The texture
 * rectangle (t0u, t0v)-(t1u, t1v) (0..1, top-left origin) runs along u and v from o.
 */
struct Quad {
  Vec3 o, u, v;
  Vec3 n; // outward normal (culling, lighting)
  float t0u = 0, t0v = 0, t1u = 1, t1v = 1;
  TexFace tex = TexFace::Side;
  float shade = 1.0f;
  bool twoSided = false; // plants, rails: seen from both sides
  bool onSide = false;   // lies on the cell's side toward n: hidden by a full block there
};

struct Shape {
  std::vector<Quad> quads;
  bool full = false; // a whole cube: hides the faces of blocks next to it
};

/** Blocks joined to their neighbours by arms (fences, panes): their shape depends on the cells around. */
enum class Family { None, Fence, Pane };
Family connectFamily(std::string_view name);

/** Whether a block is drawn as a whole cube (neighbouring fences join it, its neighbours hide faces). */
bool isFullCube(const schematic::BlockSpec &b);

/** Whether the arms of a block of family f reach a neighbour with this name. */
bool joins(Family f, const schematic::BlockSpec &neighbour);

/** Side (dx, dz: one of the four horizontal neighbours, in the block's own frame) -> whether an arm goes there. */
using ConnectFn = std::function<bool(int dx, int dz)>;

/** The block's shape in its own (structure) frame. */
Shape blockShape(const schematic::BlockSpec &b, const ConnectFn &connects = {});

/** Whether q, on its cell's side, is pressed against a face of the neighbour there that covers all of it. */
bool hiddenBy(const Quad &q, const Shape &neighbour);

/** Mirrors (x then z, around the cell centre), then turns clockwise seen from above, like a placement. */
void transformShape(Shape &s, bool mirrorX, bool mirrorZ, int rot);

} // namespace lamium::render
