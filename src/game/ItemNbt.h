// Reads the items inside a container item (a shulker box) from the game's own NBT objects in memory: the
// stack's CompoundTag user data, its "Items" list, and each entry's "Name" and "Count". Every read is checked
// against the readable memory and the objects' RTTI names, so a layout that differs gives nothing, not a crash.
#pragma once

#include <cstdint>
#include <optional>
#include <string_view>
#include <string>
#include <unordered_map>

#include "game/Memory.h"

namespace lamium::game {

/**
 * Adds the items a container item holds to `out` (item name -> count). `compoundTag` is the item's user data,
 * a CompoundTag: a polymorphic Tag whose std::map<std::string, CompoundTagVariant> follows the vtable pointer.
 * Returns how many entries were read.
 */
int addContainedItems(const ReadableMap &map, std::uintptr_t compoundTag, std::unordered_map<std::string, int> &out);

/** An IntTag's value in a CompoundTag (the item's "Damage"); nullopt when missing or not an IntTag. */
std::optional<int> intTag(const ReadableMap &map, std::uintptr_t compoundTag, std::string_view key);

} // namespace lamium::game
