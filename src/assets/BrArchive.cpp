#include "assets/BrArchive.h"

namespace lamium::assets {

namespace {

constexpr std::uint64_t kMagic = 0x267052A0B125277DULL;
constexpr std::size_t kHeader = 16, kRecord = 256, kMaxName = 247;

std::uint32_t u32(const std::uint8_t *p) {
  return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24;
}

} // namespace

std::optional<std::vector<BrEntry>> readBrArchive(std::span<const std::uint8_t> bytes) {
  if (bytes.size() < kHeader) return std::nullopt;
  const std::uint64_t magic = std::uint64_t(u32(bytes.data())) | std::uint64_t(u32(bytes.data() + 4)) << 32;
  const std::uint32_t count = u32(bytes.data() + 8), version = u32(bytes.data() + 12);
  if (magic != kMagic || version != 1) return std::nullopt;
  if (count > (bytes.size() - kHeader) / kRecord) return std::nullopt;
  const std::size_t base = kHeader + std::size_t(count) * kRecord;
  std::vector<BrEntry> out;
  out.reserve(count);
  for (std::uint32_t i = 0; i < count; i++) {
    const std::uint8_t *r = bytes.data() + kHeader + std::size_t(i) * kRecord;
    const std::size_t nameLen = r[0];
    if (nameLen > kMaxName) return std::nullopt;
    const std::size_t off = u32(r + 248), len = u32(r + 252);
    if (off > bytes.size() - base || len > bytes.size() - base - off) return std::nullopt;
    out.push_back({std::string(reinterpret_cast<const char *>(r + 1), nameLen), base + off, len});
  }
  return out;
}

} // namespace lamium::assets
