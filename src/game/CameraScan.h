// Finds an mce::Camera-like block in raw memory: right/up/forward unit vectors,
// then position, aspect ratio, field of view, near and far planes (all floats).
// Field offsets differ between builds and platforms, so we look for the shape
// of the data instead of trusting an offset.
#pragma once

#include <cstddef>
#include <cstdint>
#include <vector>

namespace lamium::game {

struct CameraBlock {
  std::size_t offset = 0; // offset of `right` in the scanned memory
  float right[3], up[3], forward[3], position[3];
  float aspect, fov, zNear, zFar;
};

/** All plausible camera blocks in [mem, mem+len), 4-byte aligned. */
std::vector<CameraBlock> scanCameraBlocks(const std::uint8_t *mem, std::size_t len);

/** Offsets of three mutually perpendicular unit vectors (any camera basis), looser than scanCameraBlocks. */
std::vector<std::size_t> scanOrthonormalTriples(const std::uint8_t *mem, std::size_t len, std::size_t maxResults = 16);

/** Offsets of 4x4 float matrices whose upper 3x3 is a rotation and whose last row/column is (0,0,0,1). */
std::vector<std::size_t> scanRotationMatrices(const std::uint8_t *mem, std::size_t len, std::size_t maxResults = 16);

/** Reads a camera block at a known offset; false if it no longer looks like one. */
bool readCameraBlock(const std::uint8_t *mem, std::size_t len, std::size_t offset, CameraBlock &out);

} // namespace lamium::game
