// Block textures from the game's own resource pack (inside the APK the launcher runs), as overlay images.
#pragma once

#include <string>

namespace lamium::game {

/**
 * Image id registered with the overlay for a block's side texture ("minecraft:oak_planks"); empty if
 * it cannot be found. The first call reads the game's resource lists (a few hundred ms): worker thread.
 */
std::string blockIcon(const std::string &blockName);

/** One line about where textures come from, for the debug text. */
std::string texturesStatus();

/** Which APKs were looked at and what was in them, for the debug file. */
std::string texturesReport();

} // namespace lamium::game
