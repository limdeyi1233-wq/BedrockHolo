// Draws the see-through ghost blocks with OpenGL ES inside the game's own frame: hooks eglSwapBuffers, renders
// the blocks with a depth buffer into a texture of its own, then blends it over the finished frame. No limit on
// the number of blocks and full texture detail, unlike the overlay's draw commands.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lamium::game::ghostgl {

struct Vertex {
  float pos[3];   // relative to Mesh::origin
  float local[2]; // 0..1 across the texture tile
  float tile[2];  // the tile's top-left corner in the atlas (0..1)
  float shade;    // face light
  float edge[2];  // distance along the quad's two edges (blocks), for the outline
  float size[2];  // the quad's edge lengths (blocks)
};

struct Atlas {
  int width = 0, height = 0; // pixels
  int tile = 16;             // tile side in pixels
  std::vector<std::uint8_t> rgba;
};

struct Mesh {
  double origin[3]{};
  std::vector<Vertex> vertices;
  std::vector<std::uint32_t> indices; // two triangles per quad
  std::shared_ptr<const Atlas> atlas;
};

struct View {
  bool flipForward = false;
  bool gameFov = true; // the game's projection matrix (else fovY / fovHorizontal)
  float fovY = 70;
  bool fovHorizontal = false;
  float alpha = 0.55f;
  bool outlines = true;
  int lagFrames = 0; // draw with the camera of this many frames before the latest
  // The overlay's screen size: its width / height is the aspect the overlay's outlines line up with in the game.
  float overlayW = 0, overlayH = 0;
};

/** Brightens the dark parts of each frame (the game's UI too): strength 0..1. */
struct NightVision {
  bool on = false;
  float strength = 0.6f;
};
void setNightVision(const NightVision &nv);

/** The minimap's picture: one pixel per block column, row 0 the northmost (smallest z). */
struct MapImage {
  int width = 0, height = 0;
  double minX = 0, minZ = 0; // world x, z of the top-left pixel's corner
  std::vector<std::uint8_t> rgba;
};

struct MapMark {
  double x = 0, z = 0;
  std::uint32_t color = 0xFFFFFFFF; // 0xAARRGGBB
  bool cross = false;               // a death point
};

struct MapView {
  float x = 0, y = 0, size = 0; // the map square, overlay units from the top-left
  float overlayW = 0, overlayH = 0;
  float range = 40;             // blocks from the centre to an edge
  bool rotate = true;           // the view direction points up (else north)
  std::vector<MapMark> marks;
};

/** What the minimap shows from the next frame on; a null image hides it. */
void setMinimap(std::shared_ptr<const MapImage> image, const MapView &view);

/** Worker thread: hooks the frame swap once the graphics library is loaded. True when hooked or given up. */
bool install(std::string &status);

/** What to draw from the next frame on; a null mesh draws nothing. */
void setScene(std::shared_ptr<const Mesh> mesh, const View &view);

/** Whether blocks were drawn in the last second (else the overlay draws them). */
bool active();

/** Frames drawn so far (blocks, night vision or the minimap). */
std::uint64_t frames();

/** One line for the debug text. */
std::string status();

} // namespace lamium::game::ghostgl
