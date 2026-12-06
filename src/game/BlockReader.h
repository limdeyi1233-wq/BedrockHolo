// Reads the blocks in the world through the renderer's block source (IConstBlockSource::getBlock),
// on the render thread inside the frame hook, a limited number per frame.
#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

#include "game/BlockTag.h"
#include "schematic/McStructure.h"
#include "schematic/Placement.h"

namespace lamium::game {

class ReadableMap;

inline std::uint64_t packPos(int x, int y, int z) {
  return (std::uint64_t(std::uint32_t(x + (1 << 25)) & 0x3FFFFFF) << 38) |
         (std::uint64_t(std::uint32_t(y + 2048) & 0xFFF) << 26) | (std::uint64_t(std::uint32_t(z + (1 << 25)) & 0x3FFFFFF));
}

/** Results of one full pass over the requested positions. BlockInfo pointers stay valid for the session. */
using BlockSnapshot = std::unordered_map<std::uint64_t, const BlockInfo *>;

/**
 * Positions to read, replacing the previous list (worker thread); `extra`: positions whose second layer (the
 * water of a waterlogged block) is read too.
 */
void setBlockQueries(std::vector<schematic::Vec3i> positions, std::vector<schematic::Vec3i> extra = {});

/** Latest completed pass; null until the first one finishes. */
std::shared_ptr<const BlockSnapshot> blockSnapshot();

/** The second layer at the `extra` positions, from the same pass. */
std::shared_ptr<const BlockSnapshot> extraSnapshot();

/** One-line status for the overlay. */
std::string blockReaderStatus();

/** Text for the debug dump. */
std::string blockReaderReport();

/** A redstone part and the power it shows (0..15; on/off parts 0 or 15). */
struct PowerCell {
  int x = 0, y = 0, z = 0;
  std::uint8_t power = 0;
  float top = 0;     // its top above the cell's bottom, where the number goes
  bool wire = false; // redstone dust
};

struct PowerSnapshot {
  int minX = 0, minY = 0, minZ = 0, sx = 0, sy = 0, sz = 0;
  std::vector<std::uint8_t> kinds; // per cell, index (y * sz + z) * sx + x: 0 empty, 1 full and opaque, 2 other
  std::vector<PowerCell> cells;
  [[nodiscard]] int kindAt(int x, int y, int z) const {
    x -= minX, y -= minY, z -= minZ;
    if (x < 0 || y < 0 || z < 0 || x >= sx || y >= sy || z >= sz) return -1;
    return kinds[(std::size_t(y) * std::size_t(sz) + std::size_t(z)) * std::size_t(sx) + std::size_t(x)];
  }
};

/** What the redstone display wants read around the player (radius across, height up and down); off stops it. */
void setPowerScan(bool on, int radius, int height);

/** Latest reading; null while off or before the first one. */
std::shared_ptr<const PowerSnapshot> powerSnapshot();

/** "" while fine, else why the light levels (info HUD) cannot be read (this game version). */
std::string lightProblem();

/** For the info HUD, read every frame: the block under the crosshair and the light at the feet. */
struct HudReads {
  bool valid = false;
  const BlockInfo *target = nullptr; // null: nothing within reach
  int tx = 0, ty = 0, tz = 0;
  bool lightOk = false;
  std::uint8_t blockLight = 0, skyLight = 0;
};
void setHudReads(bool on);
HudReads hudReads();

/** Render thread, from the frame hook: finds the block source once, then reads a batch of queries. */
void blockReaderFrame(const std::uint8_t *renderer, std::size_t rendererLen, const ReadableMap &map,
                      std::uintptr_t moduleLo, std::uintptr_t moduleHi, const float *cameraPos,
                      const float *cameraForward);

} // namespace lamium::game
