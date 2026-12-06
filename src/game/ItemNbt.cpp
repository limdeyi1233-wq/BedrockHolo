#include "game/ItemNbt.h"

#include <optional>
#include <vector>

namespace lamium::game {

namespace {

// libc++ std::map<std::string, CompoundTagVariant> after the Tag's vtable pointer: begin node (+8), the end node
// whose left child is the root (+16), size (+24). A node: left, right, parent, colour, then the key and the value.
constexpr std::size_t kMapRoot = 16, kMapSize = 24; // from the Tag
constexpr std::size_t kNodeLeft = 0, kNodeRight = 8, kNodeKey = 32, kNodeValue = 56;
constexpr std::size_t kVariantSize = 48; // a CompoundTagVariant, for lists that hold them inline
constexpr std::size_t kMaxEntries = 64;

std::optional<std::uintptr_t> ptr(const ReadableMap &map, std::uintptr_t a) { return map.read<std::uintptr_t>(a); }

/** The value (a Tag inside its variant) stored under key in a CompoundTag, or 0. */
std::uintptr_t find(const ReadableMap &map, std::uintptr_t compound, std::string_view key) {
  const auto size = ptr(map, compound + kMapSize);
  const auto root = ptr(map, compound + kMapRoot);
  if (!size || !root || *size > kMaxEntries) return 0;
  std::vector<std::uintptr_t> todo{*root};
  for (std::size_t visited = 0; !todo.empty() && visited <= *size; visited++) {
    const auto node = todo.back();
    todo.pop_back();
    if (!node || !map.readable(node, kNodeValue + 8)) continue;
    if (readCxxString(map, node + kNodeKey) == key) return node + kNodeValue;
    for (auto side : {kNodeLeft, kNodeRight})
      if (auto child = ptr(map, node + side); child && *child) todo.push_back(*child);
  }
  return 0;
}

/** The CompoundTags of a ListTag: held by pointer (unique_ptr<Tag>) or inline (CompoundTagVariant). */
std::vector<std::uintptr_t> compounds(const ReadableMap &map, std::uintptr_t list) {
  std::vector<std::uintptr_t> out;
  if (typeNameOf(map, list) != "7ListTag") return out;
  const auto begin = ptr(map, list + 8), end = ptr(map, list + 16);
  if (!begin || !end || *end < *begin || *end - *begin > kMaxEntries * kVariantSize) return out;
  const std::size_t bytes = *end - *begin;
  if (bytes % 8 == 0 && bytes / 8 <= kMaxEntries) {
    for (std::uintptr_t a = *begin; a < *end; a += 8)
      if (auto p = ptr(map, a); p && *p && typeNameOf(map, *p) == "11CompoundTag") out.push_back(*p);
    if (out.size() == bytes / 8) return out;
    out.clear();
  }
  if (bytes % kVariantSize == 0)
    for (std::uintptr_t a = *begin; a < *end; a += kVariantSize)
      if (typeNameOf(map, a) == "11CompoundTag") out.push_back(a);
  return out;
}

} // namespace

int addContainedItems(const ReadableMap &map, std::uintptr_t compoundTag, std::unordered_map<std::string, int> &out) {
  if (!compoundTag || typeNameOf(map, compoundTag) != "11CompoundTag") return 0;
  const auto items = find(map, compoundTag, "Items");
  if (!items) return 0;
  int read = 0;
  for (const auto entry : compounds(map, items)) {
    const auto name = find(map, entry, "Name"), count = find(map, entry, "Count");
    if (!name || !count || typeNameOf(map, name) != "9StringTag" || typeNameOf(map, count) != "7ByteTag") continue;
    const auto id = readCxxString(map, name + 8);
    const auto n = map.read<std::uint8_t>(count + 8);
    if (!id || id->empty() || !n || !*n) continue;
    out[id->find(':') == std::string::npos ? "minecraft:" + *id : *id] += *n;
    read++;
  }
  return read;
}

std::optional<int> intTag(const ReadableMap &map, std::uintptr_t compoundTag, std::string_view key) {
  if (!compoundTag || typeNameOf(map, compoundTag) != "11CompoundTag") return std::nullopt;
  const auto tag = find(map, compoundTag, key);
  if (!tag || typeNameOf(map, tag) != "6IntTag") return std::nullopt;
  return map.read<std::int32_t>(tag + 8);
}

} // namespace lamium::game
