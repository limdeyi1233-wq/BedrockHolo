#include "schematic/Materials.h"

#include <algorithm>
#include <unordered_map>

namespace lamium::schematic {

namespace {

bool stateIs(const BlockSpec &b, const char *key, std::int32_t value) {
  auto it = b.states.find(key);
  if (it == b.states.end()) return false;
  const auto *v = std::get_if<std::int32_t>(&it->second);
  return v && *v == value;
}

/** Item a palette entry is placed with, and how many; count 0 = not counted. */
std::pair<std::string, int> asItem(const BlockSpec &b) {
  if (b.isAir() || b.isVoid()) return {{}, 0};
  if (stateIs(b, "upper_block_bit", 1) || stateIs(b, "head_piece_bit", 1)) return {{}, 0};
  std::string name = b.name;
  // minecraft:double_stone_block_slab -> minecraft:stone_block_slab, minecraft:oak_double_slab -> minecraft:oak_slab
  if (auto p = name.find("double_stone_block_slab"); p != std::string::npos) {
    name.erase(p, 7);
    return {name, 2};
  }
  if (auto p = name.find("_double_slab"); p != std::string::npos) {
    name.replace(p, 12, "_slab");
    return {name, 2};
  }
  if (auto p = name.find("double_slab"); p != std::string::npos) {
    name.replace(p, 11, "slab");
    return {name, 2};
  }
  return {name, 1};
}

} // namespace

std::vector<MaterialLine> countMaterials(const McStructure &s, int yMin, int yMax) {
  yMin = std::max(yMin, 0);
  yMax = std::min(yMax, s.size.y - 1);
  std::vector<std::int64_t> perPalette(s.palette.size(), 0);
  for (int x = 0; x < s.size.x; x++)
    for (int y = yMin; y <= yMax; y++)
      for (int z = 0; z < s.size.z; z++) {
        const auto i = s.at(x, y, z);
        if (i >= 0 && std::size_t(i) < perPalette.size()) perPalette[std::size_t(i)]++;
      }
  std::unordered_map<std::string, std::int64_t> byName;
  for (std::size_t i = 0; i < perPalette.size(); i++) {
    if (!perPalette[i]) continue;
    auto [name, n] = asItem(s.palette[i]);
    if (n) byName[name] += perPalette[i] * n;
  }
  std::vector<MaterialLine> out;
  out.reserve(byName.size());
  for (auto &[name, count] : byName) out.push_back({name, count});
  std::sort(out.begin(), out.end(), [](const MaterialLine &a, const MaterialLine &b) {
    return a.count != b.count ? a.count > b.count : a.name < b.name;
  });
  return out;
}

std::string stacksText(std::int64_t count) {
  if (count < 64) return std::to_string(count);
  const auto stacks = count / 64, rest = count % 64;
  return std::to_string(stacks) + " 组" + (rest ? " + " + std::to_string(rest) : "");
}

} // namespace lamium::schematic
