// Bill of materials for a structure: how many of each block (as items) it needs.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "schematic/McStructure.h"

namespace lamium::schematic {

struct MaterialLine {
  std::string name;     // "minecraft:stone"
  std::int64_t count = 0;
};

/**
 * Counts the blocks in structure layers yMin..yMax (inclusive, local y), the way they are placed as items:
 * the upper half of doors and tall plants and the head of beds are not counted, a double slab counts as
 * two slabs. Air, structure_void and empty cells are skipped. Sorted by count, most first.
 */
std::vector<MaterialLine> countMaterials(const McStructure &s, int yMin, int yMax);

/** Item a block is placed with and how many it takes ({"", 0} for air, upper halves, bed heads). */
std::pair<std::string, int> itemFor(const BlockSpec &block);

/**
 * Item the player holds to place a block, by game id: like itemFor, but with the item's own id where it
 * differs from the block's ("minecraft:redstone" for redstone_wire). {"", 0} also for blocks no item places
 * (flowing liquids, fire, portals, piston heads). Still water and lava: their buckets.
 */
std::pair<std::string, int> heldItemFor(const BlockSpec &block);

/** "19 组 + 18" for 1234 (stacks of 64); just the number below 64. */
std::string stacksText(std::int64_t count);

} // namespace lamium::schematic
