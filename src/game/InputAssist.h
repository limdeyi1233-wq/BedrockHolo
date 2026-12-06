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
/**
 * Edge guard: stops the player at block edges. Cuts the move input (PlayerMovement::calculateMoveVector) so the
 * player, sliding to a stop, stays on the ground, `margin` blocks inside it; where that function is not found,
 * holds sneak at edges instead.
 */
void setEdgeGuard(bool on, float margin);
/** Ticks the move input was cut so far. */
std::uint64_t edgeGuarded();
void setAttack(bool on, int intervalTicks); // a click every interval (20 ticks = 1 second)
/** Keeps attack (the left button) held down, as if the button stayed pressed. */
void setHoldAttack(bool on);
/** Auto use: a right click (use / place / interact) every interval (20 ticks = 1 second). */
void setUse(bool on, int intervalTicks);

/**
 * The jump button as the move input saw it last (MoveInputState JumpDown): 1 held, 0 not, -1 unknown (not hooked,
 * or not seen in the last half second).
 */
int jumpHeld();

/** One line for the overlay. */
std::string status();

} // namespace lamium::game::input
