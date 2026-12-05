#include "assets/Image.h"

#include <algorithm>
#include <cstdlib>
#include <cstring>

#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_ONLY_TGA
#define STBI_NO_STDIO
#define STBI_NO_HDR
#define STBI_NO_LINEAR
#define STBI_MAX_DIMENSIONS 8192
#if defined(__clang__)
#pragma clang diagnostic push
#pragma clang diagnostic ignored "-Wunused-function"
#pragma clang diagnostic ignored "-Wsign-compare"
#pragma clang diagnostic ignored "-Wimplicit-fallthrough"
#elif defined(__GNUC__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#pragma GCC diagnostic ignored "-Wsign-compare"
#pragma GCC diagnostic ignored "-Wimplicit-fallthrough"
#endif
#include "stb_image.h"
#if defined(__clang__)
#pragma clang diagnostic pop
#elif defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

namespace lamium::assets {

std::optional<Image> decodeImage(std::span<const std::uint8_t> data) {
  if (data.empty() || data.size() > (64u << 20)) return std::nullopt;
  int w = 0, h = 0, n = 0;
  unsigned char *px = stbi_load_from_memory(data.data(), int(data.size()), &w, &h, &n, 4);
  if (!px) return std::nullopt;
  Image img;
  img.width = w;
  img.height = h;
  img.rgba.assign(px, px + std::size_t(w) * std::size_t(h) * 4);
  stbi_image_free(px);
  return img;
}

std::optional<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> data, std::uint64_t expectedSize) {
  if (expectedSize > (64u << 20) || data.size() > (64u << 20)) return std::nullopt;
  std::vector<std::uint8_t> out(std::size_t(expectedSize) + 1);
  const int n = stbi_zlib_decode_noheader_buffer(reinterpret_cast<char *>(out.data()), int(out.size()),
                                                 reinterpret_cast<const char *>(data.data()), int(data.size()));
  if (n < 0) return std::nullopt;
  out.resize(std::size_t(n));
  return out;
}

Image iconFrom(const Image &t, int size) {
  Image out;
  out.width = out.height = size;
  out.rgba.assign(std::size_t(size) * std::size_t(size) * 4, 0);
  const int side = std::min(t.width, t.height);
  if (side <= 0) return out;
  for (int y = 0; y < size; y++)
    for (int x = 0; x < size; x++) {
      const int sx = x * side / size, sy = y * side / size;
      std::memcpy(&out.rgba[(std::size_t(y) * std::size_t(size) + std::size_t(x)) * 4],
                  &t.rgba[(std::size_t(sy) * std::size_t(t.width) + std::size_t(sx)) * 4], 4);
    }
  return out;
}

} // namespace lamium::assets
