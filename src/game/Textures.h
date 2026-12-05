// Block textures from the game's own resource pack (inside the APK the launcher runs), as overlay images.
#pragma once

#include <filesystem>
#include <string>

namespace lamium::game {

/**
 * Image id registered with the overlay for a block's side texture ("minecraft:oak_planks"); empty if
 * it cannot be found. The first call reads the game's resource lists (a few hundred ms): worker thread.
 */
std::string blockIcon(const std::string &blockName);

/**
 * Folder where the user can put textures: .zip/.mcpack resource packs or loose .png/.tga files, in any
 * layout; they are matched by file name ("glass_white.png") and win over the game's own.
 */
void setTextureImportDir(const std::filesystem::path &dir);

/** Read the game's and the imported textures again on the next icon request. */
void reloadTextures();

/** One line about where textures come from, for the debug text. */
std::string texturesStatus();

/** Which APKs were looked at and what was in them, for the debug file. */
std::string texturesReport();

} // namespace lamium::game
