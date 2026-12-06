// Presses the game's own buttons for the player: keeps sprint held, holds sneak at block edges (edge guard) and
// clicks attack on a timer. Hooks InputHandler::tick (found by its code) and, after the game has handled the
// frame's input, calls the handlers the game registered for "button.sprint", "button.sneak" and
// "button.destroy_or_attack", the same way a key or the touch buttons do. Works on servers too: it is the
// client's input.
#pragma once

#include <string>

namespace lamium::game::input {

/** Worker thread, repeatedly until it returns true (hooked, or given up: see status). */
bool install(std::string &status);

/** What to press. Paused while the world is not being drawn (menus, loading). */
void setSprint(bool on);
void setEdgeGuard(bool on);                 // sneak held while the player stands at a drop (BlockReader's edge scan)
void setAttack(bool on, int intervalTicks); // a click every interval (20 ticks = 1 second)

/** One line for the overlay. */
std::string status();

} // namespace lamium::game::input
