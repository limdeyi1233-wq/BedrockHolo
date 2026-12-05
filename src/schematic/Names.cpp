#include "schematic/Names.h"

#include <algorithm>
#include <iterator>
#include <utility>

namespace lamium::schematic {

namespace {

// Sorted by id (the generator writes them in order).
constexpr std::pair<std::string_view, std::string_view> kNames[] = {
#include "schematic/ZhNames.inc"
};

std::string_view shortId(std::string_view id) {
  if (id.substr(0, 10) == "minecraft:") id.remove_prefix(10);
  return id;
}

} // namespace

std::string_view zhName(std::string_view id) {
  id = shortId(id);
  auto it = std::lower_bound(std::begin(kNames), std::end(kNames), id,
                             [](const auto &e, std::string_view k) { return e.first < k; });
  return it != std::end(kNames) && it->first == id ? it->second : std::string_view{};
}

std::string displayName(std::string_view id, bool chinese) {
  if (chinese)
    if (auto zh = zhName(id); !zh.empty()) return std::string(zh);
  return std::string(shortId(id));
}

} // namespace lamium::schematic
