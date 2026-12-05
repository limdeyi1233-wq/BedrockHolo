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
  static constexpr std::array<std::string_view, 16> kNames = {
      "air",       "cave_air",   "void_air",  "water",       "flowing_water", "lava",      "flowing_lava",
      "short_grass", "tallgrass", "tall_grass", "fern",        "large_fern",    "snow_layer", "deadbush",
      "seagrass",  "structure_void"};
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
  if (n == "water" || n == "flowing_water") return "water";
  if (n == "lava" || n == "flowing_lava") return "lava";
  return {};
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

bool isVolatileState(std::string_view key) {
  return key == "update_bit" || key == "persistent_bit" || key == "stability" || key == "stability_check" ||
         key == "age_bit";
}

CellStatus compareBlock(const BlockSpec &expected, std::string_view actualName, const StateMap &actualStates) {
  const bool wantAir = expected.isAir();
  const bool haveNothing = isReplaceable(actualName);
  if (wantAir) return haveNothing ? CellStatus::Correct : CellStatus::Extra;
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
