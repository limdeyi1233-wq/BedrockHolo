#include "assets/Zip.h"

#include <cstdio>
#include <cstring>
#include <memory>

#include "assets/Image.h"

namespace lamium::assets {

namespace {

struct FileCloser {
  void operator()(FILE *f) const { std::fclose(f); }
};
using File = std::unique_ptr<FILE, FileCloser>;

std::uint16_t u16(const std::uint8_t *p) { return std::uint16_t(p[0] | p[1] << 8); }
std::uint32_t u32(const std::uint8_t *p) { return std::uint32_t(p[0]) | std::uint32_t(p[1]) << 8 | std::uint32_t(p[2]) << 16 | std::uint32_t(p[3]) << 24; }
std::uint64_t u64(const std::uint8_t *p) { return std::uint64_t(u32(p)) | std::uint64_t(u32(p + 4)) << 32; }

bool readAt(FILE *f, std::uint64_t off, void *buf, std::size_t n) {
  if (fseeko(f, off_t(off), SEEK_SET) != 0) return false;
  return std::fread(buf, 1, n, f) == n;
}

} // namespace

std::optional<ZipFile> ZipFile::open(const std::filesystem::path &path) {
  File f(std::fopen(path.c_str(), "rb"));
  if (!f) return std::nullopt;
  if (fseeko(f.get(), 0, SEEK_END) != 0) return std::nullopt;
  const std::uint64_t fileSize = std::uint64_t(ftello(f.get()));
  if (fileSize < 22) return std::nullopt;
  // End of central directory: in the last 64 KB + 22 bytes.
  const std::uint64_t tail = std::min<std::uint64_t>(fileSize, 65536 + 22);
  std::vector<std::uint8_t> buf(tail);
  if (!readAt(f.get(), fileSize - tail, buf.data(), tail)) return std::nullopt;
  std::int64_t eocd = -1;
  for (std::int64_t i = std::int64_t(tail) - 22; i >= 0; i--)
    if (u32(&buf[std::size_t(i)]) == 0x06054b50) {
      eocd = i;
      break;
    }
  if (eocd < 0) return std::nullopt;
  const std::uint8_t *e = &buf[std::size_t(eocd)];
  std::uint64_t count = u16(e + 10), cdSize = u32(e + 12), cdOffset = u32(e + 16);
  // Zip64: locator just before the end record.
  if ((cdOffset == 0xFFFFFFFF || count == 0xFFFF) && eocd >= 20 && u32(e - 20) == 0x07064b50) {
    std::uint8_t z[56];
    if (!readAt(f.get(), u64(e - 20 + 8), z, sizeof(z)) || u32(z) != 0x06064b50) return std::nullopt;
    count = u64(z + 32);
    cdSize = u64(z + 40);
    cdOffset = u64(z + 48);
  }
  if (cdOffset + cdSize > fileSize || cdSize > (512u << 20)) return std::nullopt;
  std::vector<std::uint8_t> cd(cdSize);
  if (!readAt(f.get(), cdOffset, cd.data(), cd.size())) return std::nullopt;
  ZipFile zip;
  zip.mPath = path;
  std::size_t p = 0;
  // The 16-bit entry count wraps in big APKs written without zip64 records, so walk the whole
  // central directory instead of trusting it.
  (void)count;
  while (p + 46 <= cd.size()) {
    const std::uint8_t *h = &cd[p];
    if (u32(h) != 0x02014b50) break;
    const std::uint16_t nameLen = u16(h + 28), extraLen = u16(h + 30), commentLen = u16(h + 32);
    if (p + 46 + nameLen + extraLen > cd.size()) break;
    Entry en;
    en.method = u16(h + 10);
    en.compressed = u32(h + 20);
    en.size = u32(h + 24);
    en.localHeader = u32(h + 42);
    // Zip64 extra field for values stored as 0xFFFFFFFF.
    const std::uint8_t *x = h + 46 + nameLen, *xe = x + extraLen;
    while (x + 4 <= xe) {
      const std::uint16_t id = u16(x), len = u16(x + 2);
      if (x + 4 + len > xe) break;
      if (id == 1) {
        const std::uint8_t *v = x + 4, *ve = v + len;
        if (en.size == 0xFFFFFFFF && v + 8 <= ve) en.size = u64(v), v += 8;
        if (en.compressed == 0xFFFFFFFF && v + 8 <= ve) en.compressed = u64(v), v += 8;
        if (en.localHeader == 0xFFFFFFFF && v + 8 <= ve) en.localHeader = u64(v);
      }
      x += 4 + len;
    }
    zip.mEntries.emplace(std::string(reinterpret_cast<const char *>(h + 46), nameLen), en);
    p += 46 + nameLen + extraLen + commentLen;
  }
  return zip;
}

std::optional<std::vector<std::uint8_t>> ZipFile::read(const std::string &name, std::uint64_t maxSize) const {
  auto it = mEntries.find(name);
  if (it == mEntries.end()) return std::nullopt;
  const Entry &en = it->second;
  if (en.size > maxSize || en.compressed > maxSize) return std::nullopt;
  File f(std::fopen(mPath.c_str(), "rb"));
  if (!f) return std::nullopt;
  std::uint8_t lh[30];
  if (!readAt(f.get(), en.localHeader, lh, sizeof(lh)) || u32(lh) != 0x04034b50) return std::nullopt;
  const std::uint64_t dataOff = en.localHeader + 30 + u16(lh + 26) + u16(lh + 28);
  std::vector<std::uint8_t> raw(en.compressed);
  if (!raw.empty() && !readAt(f.get(), dataOff, raw.data(), raw.size())) return std::nullopt;
  if (en.method == 0) {
    if (raw.size() != en.size) return std::nullopt;
    return raw;
  }
  if (en.method != 8) return std::nullopt;
  auto out = inflateRaw(raw, en.size);
  if (!out || out->size() != en.size) return std::nullopt;
  return out;
}

std::vector<std::string> ZipFile::list(std::string_view prefix) const {
  std::vector<std::string> out;
  for (const auto &[name, e] : mEntries)
    if (std::string_view(name).substr(0, prefix.size()) == prefix) out.push_back(name);
  return out;
}

} // namespace lamium::assets
