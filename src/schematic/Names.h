// Names to show for blocks: the game's Simplified Chinese name, or the id without "minecraft:".
#pragma once

#include <string>
#include <string_view>

namespace lamium::schematic {

/** Chinese name of a block or item id ("minecraft:white_stained_glass" -> "白色玻璃"); empty if unknown. */
std::string_view zhName(std::string_view id);

/** What to show for an id: the Chinese name when chinese is set and one is known, else the short id. */
std::string displayName(std::string_view id, bool chinese = true);

} // namespace lamium::schematic
