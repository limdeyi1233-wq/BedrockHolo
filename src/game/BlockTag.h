// Reads a game Block's name and states from its serialization tag (a CompoundTag inside the Block).
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "game/Memory.h"
#include "schematic/McStructure.h"

namespace lamium::game {

/** A block as the game describes it: full name and states, from its serialization tag. */
struct BlockInfo {
  std::string name; // "minecraft:oak_stairs"
  schematic::StateMap states;
};

/** Finds where Block keeps its tag on first use, then reads blocks. One per thread. */
class BlockTagReader {
public:
  bool read(const ReadableMap &map, std::uintptr_t block, BlockInfo &out);
  [[nodiscard]] std::size_t tagOffset() const { return mOffset; }

private:
  std::size_t mOffset = SIZE_MAX;
};

} // namespace lamium::game
