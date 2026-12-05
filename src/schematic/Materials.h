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

/** "19 组 + 18" for 1234 (stacks of 64); just the number below 64. */
std::string stacksText(std::int64_t count);

} // namespace lamium::schematic
