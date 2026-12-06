// Night vision for the world only, as the game's own effect looks: the light data the renderer builds each frame
// (BaseLightTextureImageBuilder::createBaseLightTextureData) is changed to say the player has night vision. No
// effect is given and nothing is sent; the game's screens and buttons stay as they are. Works on servers too.
#pragma once

#include <string>

namespace lamium::game::nightvision {

/** Worker thread, repeatedly until it returns true (hooked, or given up: see status). */
bool install(std::string &status);

/** On or off, and how strong (0..1), from the next frame on. */
void set(bool on, float strength);

/** One line for the debug text. */
std::string status();

} // namespace lamium::game::nightvision
