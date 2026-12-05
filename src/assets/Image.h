// PNG / TGA decoding (stb_image) and raw deflate.
#pragma once

#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace lamium::assets {

struct Image {
  int width = 0, height = 0;
  std::vector<std::uint8_t> rgba; // width * height * 4
};

/** Decodes a PNG or TGA file into RGBA; nullopt on failure. */
std::optional<Image> decodeImage(std::span<const std::uint8_t> data);

/** Inflates raw deflate data (zip method 8). */
std::optional<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> data, std::uint64_t expectedSize);

/** The top square of a texture (animated textures are vertical strips), scaled up without smoothing. */
Image iconFrom(const Image &texture, int size);

} // namespace lamium::assets
