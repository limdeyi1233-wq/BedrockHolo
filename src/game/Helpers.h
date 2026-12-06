// Builds the redstone power display as a mesh drawn by ghostgl: on every redstone part near the player a small
// pixel number with its power (0..15), lying flat on its top, hidden behind the full blocks that were read.
#pragma once

#include <memory>

#include "game/BlockReader.h"
#include "game/GhostGL.h"

namespace lamium::game::helpers {

struct Options {
  bool hideZero = false; // leave out the parts without power
  double eye[3]{};       // camera position
  int facing = 0;        // where the numbers' tops point: 0 +z, 1 -x, 2 -z, 3 +x (the way the player looks)
};

/** The direction (as Options::facing) closest to a forward vector. */
int facingOf(double forwardX, double forwardZ);

/** The digits 0..9 (3 × 5 pixels each) and a solid patch, white on clear. */
std::shared_ptr<const ghostgl::Atlas> font();

/** Null when there is nothing to draw. */
std::shared_ptr<ghostgl::HelperMesh> build(const PowerSnapshot *power, const Options &o);

} // namespace lamium::game::helpers
