#include "schematic/Verify.h"

#include <array>

namespace lamium::schematic {

namespace {

std::string_view shortName(std::string_view n) {
  constexpr std::string_view kNs = "minecraft:";
  return n.substr(0, kNs.size()) == kNs ? n.substr(kNs.size()) : n;
}

} // namespace

bool isReplaceable(std::string_view name) {
  static constexpr std::array<std::string_view, 17> kNames = {
      "air",         "cave_air",  "void_air",   "water", "flowing_water", "lava",       "flowing_lava",
      "bubble_column", "short_grass", "tallgrass", "tall_grass", "fern", "large_fern",  "snow_layer",
      "deadbush",    "seagrass",  "structure_void"};
  const auto n = shortName(name);
  for (auto k : kNames)
    if (n == k) return true;
  return false;
}

bool isRail(std::string_view name) {
  const auto n = shortName(name);
  return n == "rail" || n == "golden_rail" || n == "detector_rail" || n == "activator_rail";
}

std::string_view liquidFamily(std::string_view name) {
  const auto n = shortName(name);
  if (n == "water" || n == "flowing_water" || n == "bubble_column") return "water";
  if (n == "lava" || n == "flowing_lava") return "lava";
  return {};
}

bool isLiquidBlock(std::string_view name) {
  const auto n = shortName(name);
  return n == "water" || n == "flowing_water" || n == "lava" || n == "flowing_lava";
}

namespace {

bool sourceDepth(const StateMap &states) {
  auto it = states.find("liquid_depth");
  if (it == states.end()) return true;
  const auto *v = std::get_if<std::int32_t>(&it->second);
  return !v || *v == 0;
}

} // namespace

bool isLiquidSource(const BlockSpec &b) { return !liquidFamily(b.name).empty() && sourceDepth(b.states); }

std::int32_t waterIn(const McStructure &s, int x, int y, int z) {
  const auto e = s.extraAt(x, y, z), b = s.at(x, y, z);
  if (e < 0 || std::size_t(e) >= s.palette.size() || b < 0 || std::size_t(b) >= s.palette.size()) return -1;
  const auto &main = s.palette[std::size_t(b)];
  if (main.isAir() || main.isVoid() || isLiquidBlock(main.name)) return -1;
  const auto &w = s.palette[std::size_t(e)];
  return liquidFamily(w.name) == "water" && isLiquidSource(w) ? e : -1;
}

bool isVolatileState(std::string_view key) {
  return key == "update_bit" || key == "persistent_bit" || key == "stability" || key == "stability_check" ||
         key == "age_bit" || key == "drag_down"; // bubble columns follow the block under them
}

CellStatus compareBlock(const BlockSpec &expected, std::string_view actualName, const StateMap &actualStates) {
  const bool wantAir = expected.isAir();
  const bool haveNothing = isReplaceable(actualName);
  if (wantAir) return haveNothing ? CellStatus::Correct : CellStatus::Extra;
  if (shortName(expected.name) == "bubble_column") { // water over soul sand / magma: a bucket, then the game
    if (shortName(actualName) == "bubble_column") return CellStatus::Correct;
    return haveNothing ? CellStatus::Missing : CellStatus::WrongBlock;
  }
  if (isLiquidSource(expected)) { // still water / lava: placed with a bucket
    const auto family = liquidFamily(expected.name);
    if (liquidFamily(actualName) == family && sourceDepth(actualStates)) return CellStatus::Correct;
    return haveNothing ? CellStatus::Missing : CellStatus::WrongBlock;
  }
  if (expected.name == actualName) {
    for (const auto &[key, value] : expected.states) {
      if (isVolatileState(key)) continue;
      auto it = actualStates.find(key);
      if (it == actualStates.end() || it->second != value) return CellStatus::WrongState;
    }
    return CellStatus::Correct;
  }
  if (isReplaceable(expected.name) && haveNothing) return CellStatus::Correct;
  return haveNothing ? CellStatus::Missing : CellStatus::WrongBlock;
}

} // namespace lamium::schematic
