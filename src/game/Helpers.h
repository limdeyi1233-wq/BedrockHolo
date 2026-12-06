// Builds the chunk borders and the light numbers as a mesh painted on the block tops (drawn by ghostgl), like a
// shader pack does it: thin lines along the chunk edges on the ground, and on every block top two small numbers,
// the block light (red) and the sky light (green).
#pragma once

#include <memory>

#include "game/BlockReader.h"
#include "game/GhostGL.h"

namespace lamium::game::helpers {

struct Options {
  bool chunkBorders = false;
  bool lightNumbers = false;
  bool skyLight = true;  // the green number too
  double eye[3]{};       // camera position
  int facing = 0;        // where the numbers' tops point: 0 +z, 1 -x, 2 -z, 3 +x (the way the player looks)
};

/** The direction (as Options::facing) closest to a forward vector. */
int facingOf(double forwardX, double forwardZ);

/** The digits 0..9 (3 × 5 pixels each) and a solid patch, white on clear. */
std::shared_ptr<const ghostgl::Atlas> font();

/** Null when there is nothing to draw. */
std::shared_ptr<ghostgl::HelperMesh> build(const LightSnapshot *light, const SurfaceMap *surface, const Options &o);

} // namespace lamium::game::helpers
