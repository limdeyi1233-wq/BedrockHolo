// Reader for Mojang's .brarchive bundles (uncompressed: 16-byte header, 256-byte entry records, contents).
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace lamium::assets {

struct BrEntry {
  std::string name;          // as stored, e.g. "glass_white.png"
  std::size_t offset = 0;    // absolute offset of the contents in the archive bytes
  std::size_t size = 0;
};

/** Entries of an archive; nullopt if the bytes are not a version 1 .brarchive or an entry lies outside them. */
std::optional<std::vector<BrEntry>> readBrArchive(std::span<const std::uint8_t> bytes);

} // namespace lamium::assets
