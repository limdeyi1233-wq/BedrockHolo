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

/** One column of the minimap: the top block as seen from above (or, in the cave view, below the head). */
struct MapColumn {
  const BlockInfo *block = nullptr; // null: not read yet, or nothing found (a chunk not loaded)
  std::int16_t y = 0;               // height of that block
  std::uint8_t depth = 0;           // when it is water: how many blocks of water
  bool scanned = false;
  bool wall = false;                // cave view: solid at head height
  std::uint32_t pass = 0;           // scan pass that last read it in full
};

struct MinimapSnapshot {
  int centerX = 0, centerZ = 0, radius = 0; // cells cover centre ± radius
  bool cave = false;
  std::vector<MapColumn> cells; // (2r+1)², rows from north (smallest z) to south, west to east in a row
};

/** What the minimap wants read: off stops the reading. caveMode: 0 automatic, 1 surface, 2 cave view. */
void setMinimapScan(bool on, int radius, int caveMode);

/** Latest minimap columns around the player; null while off or before the first ones. */
std::shared_ptr<const MinimapSnapshot> minimapSnapshot();

/** Render thread, from the frame hook: finds the block source once, then reads a batch of queries. */
void blockReaderFrame(const std::uint8_t *renderer, std::size_t rendererLen, const ReadableMap &map,
                      std::uintptr_t moduleLo, std::uintptr_t moduleHi, const float *cameraPos);

} // namespace lamium::game
