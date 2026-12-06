// Builds the redstone power display as a mesh drawn by ghostgl, the way the "红区亮显夜矿透" shader pack draws
// it: on the top of every redstone dust near the player its power as a small white number, with two lines and the
// power in binary (four marks, the highest bit on the left) under it. Fixed to the world, read facing north.
#pragma once

#include <memory>

#include "game/BlockReader.h"
#include "game/GhostGL.h"

namespace lamium::game::helpers {

struct Options {
  bool hideZero = false; // leave out the dust without power
  double eye[3]{};       // camera position
};

/** A white patch to draw with. */
std::shared_ptr<const ghostgl::Atlas> font();

/** Null when there is nothing to draw. */
std::shared_ptr<ghostgl::HelperMesh> build(const PowerSnapshot *power, const Options &o);

} // namespace lamium::game::helpers
