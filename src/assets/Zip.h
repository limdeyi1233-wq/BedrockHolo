// Minimal reader for zip archives (APKs): central directory, stored and deflated entries.
#pragma once

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

namespace lamium::assets {

class ZipFile {
public:
  /** Reads the central directory; nullopt if the file is not a readable zip. */
  static std::optional<ZipFile> open(const std::filesystem::path &path);

  [[nodiscard]] bool contains(const std::string &name) const { return mEntries.count(name) != 0; }
  /** Entry contents; nullopt if missing, unsupported or corrupt. Entries above maxSize are refused. */
  [[nodiscard]] std::optional<std::vector<std::uint8_t>> read(const std::string &name,
                                                              std::uint64_t maxSize = 64u << 20) const;
  /** Names starting with prefix. */
  [[nodiscard]] std::vector<std::string> list(std::string_view prefix) const;
  [[nodiscard]] const std::filesystem::path &path() const { return mPath; }

private:
  struct Entry {
    std::uint16_t method = 0;
    std::uint64_t compressed = 0, size = 0, localHeader = 0;
  };
  std::filesystem::path mPath;
  std::unordered_map<std::string, Entry> mEntries;
};

} // namespace lamium::assets
