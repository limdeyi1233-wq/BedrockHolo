// A Bedrock .mcstructure file: size, block palette and per-cell indices.
#pragma once

#include <cstdint>
#include <filesystem>
#include <map>
#include <span>
#include <stdexcept>
#include <string>
#include <variant>
#include <vector>

namespace lamium::schematic {

/** Block state values: bytes and bools are stored as ints, like the file does. */
using StateValue = std::variant<std::int32_t, std::string>;
using StateMap = std::map<std::string, StateValue, std::less<>>;

struct BlockSpec {
  std::string name; // "minecraft:stone"
  StateMap states;
  std::int32_t version = 0;

  [[nodiscard]] bool isAir() const { return name == "minecraft:air"; }
  [[nodiscard]] bool isVoid() const { return name == "minecraft:structure_void"; }
};

struct Size {
  int x = 0, y = 0, z = 0;
  [[nodiscard]] std::int64_t volume() const { return std::int64_t(x) * y * z; }
};

class McStructure {
public:
  static constexpr std::int32_t kVoid = -1;
  /** Refuse anything larger than this many cells (about 256 MB of indices). */
  static constexpr std::int64_t kMaxVolume = 64'000'000;

  Size size;
  std::vector<BlockSpec> palette;
  std::vector<std::int32_t> blocks;      // primary layer, kVoid = keep whatever is there
  std::vector<std::int32_t> waterLayer;  // second layer (waterlogging), may be empty
  std::int32_t formatVersion = 0;
  std::string javaFormat;               // "Litematica" etc. when converted from a Java edition file, else empty
  std::vector<std::string> javaUnknown; // Java blocks with no Bedrock equivalent: left out (kept as void)
  int javaInexact = 0;                  // Java states whose properties did not all match: closest state taken

  [[nodiscard]] std::size_t index(int x, int y, int z) const {
    return (std::size_t(x) * size.y + y) * size.z + z;
  }
  /** Palette index at a cell, or kVoid; air and structure_void palette entries come back as-is. */
  [[nodiscard]] std::int32_t at(int x, int y, int z) const { return blocks[index(x, y, z)]; }
  /** Palette index in the second layer (the water of a waterlogged block), or kVoid. */
  [[nodiscard]] std::int32_t extraAt(int x, int y, int z) const {
    return waterLayer.empty() ? kVoid : waterLayer[index(x, y, z)];
  }
  /** True when the cell expects a real block (not void, air or structure_void). */
  [[nodiscard]] bool expectsBlock(int x, int y, int z) const;
  /** Cells that expect a block. */
  [[nodiscard]] std::int64_t blockCount() const;
};

class LoadError : public std::runtime_error {
public:
  using std::runtime_error::runtime_error;
};

McStructure parseMcStructure(std::span<const std::uint8_t> data);
McStructure loadMcStructure(const std::filesystem::path &path);

} // namespace lamium::schematic
