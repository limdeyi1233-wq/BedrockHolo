// Mod settings and placements, kept in <mod>/config/projection.json.
#pragma once

#include <filesystem>
#include <string>

#include "schematic/Placement.h"

namespace lamium {

struct Settings {
  schematic::Placement placement; // single placement for now
  bool preview = true;            // rotating preview panel
  int maxBoxes = 1000;            // block outlines near the camera; the overlay also caps lines at 4096
  int radius = 16;
  float fovY = 70.0f;
  int fovSource = 0; // 0 = automatic (game matrix), 1 = fovY above, 2.. = projection candidate 1..
  float lineWidth = 2.0f;
  // Alignment while the camera reading is being worked out.
  bool fovHorizontal = false;
  bool flipForward = false;
  bool alignTest = true; // box around the block under the player's feet
  bool debugText = true;
  bool showPanel = true;    // status panel, top-left
  bool materials = true;    // bill of materials under the status panel
  bool showTarget = true;   // panel about the cell under the crosshair
  int ghostStyle = 1;        // missing blocks: 0 outlines, 1 see-through textured blocks
  int ghostDetail = 0;       // texture pieces per face side (1, 2, 4 or 16); 0 = by distance
  float ghostAlpha = 0.55f;  // opacity of the textured blocks
  int gl3dLag = 0;           // 3D: draw with the camera of this many frames back
  bool gl3d = true;          // draw the textured blocks with OpenGL in the game's frame (falls back to the overlay)
  bool locked = false;      // position, turn, mirrors and file are fixed until unlocked
  bool chineseNames = true; // block names in Chinese (else game ids)
  bool errorAlert = false;  // 报错模式: say so on screen when a block goes in wrong
  bool hotReload = true;    // pick up new structure files, and reload the shown one when it changes on disk
  // Waypoints.
  bool waypoints = true;      // draw them in the world
  bool deathPoints = true;    // add one where the player dies (single player / hosted worlds)
  bool deathTemporary = true; // a death point goes away once reached
  // Player helpers.
  bool nightVision = false;   // brighten the dark parts of the picture (the game's UI too)
  int nightStrength = 60;     // 0..100
  bool restock = false;       // refill the hand from the inventory when its stack runs out (single player)
  // Minimap.
  bool minimap = false;
  int minimapSize = 220;      // side on screen, overlay units
  int minimapRange = 40;      // blocks from the centre to the edge
  bool minimapRotate = true;  // turns with the view (else north up)
  int minimapCorner = 0;      // 0 top right, 1 top left, 2 bottom left, 3 bottom right
  int minimapOffset = 0;      // moved down (top corners) or up (bottom corners) by this much
  int minimapCave = 0;        // 0 automatic, 1 surface, 2 cave view
  bool showExtra = false;   // mark blocks where the structure wants air (often just terrain)
  // Automatic placing (single-player / worlds hosted on this device).
  bool autoSelect = false;  // C: hold the item for the missing block under the crosshair
  bool printer = false;     // B: place missing blocks within reach with items from the inventory
  int printerSpeed = 8;     // blocks per second
  float reach = 4.5f;       // printer reach from the eye, blocks
  bool pasteAir = false;    // A: also clear cells the structure keeps empty
};

Settings loadSettings(const std::filesystem::path &file);
bool saveSettings(const std::filesystem::path &file, const Settings &s);

} // namespace lamium
