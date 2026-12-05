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

/**
 * Camera basis without the projection values: right, up, forward (unit, perpendicular), then the
 * position (12 floats). This is how the 1.26 Android build keeps it; aspect and fov are left at 0.
 */
std::vector<CameraBlock> scanCameraBases(const std::uint8_t *mem, std::size_t len, std::size_t maxResults = 8);

/** Reads a basis at a known offset (axis-aligned views allowed); false if it no longer looks like one. */
bool readCameraBasis(const std::uint8_t *mem, std::size_t len, std::size_t offset, CameraBlock &out);

struct ProjectionInfo {
  std::size_t offset = 0;
  float fovY = 0;   // radians
  float aspect = 0; // width / height
};

/**
 * Perspective projection matrices (either memory order, any depth range): only the diagonal,
 * the depth terms and a small jitter offset are non-zero. Reports the vertical FOV and aspect.
 */
std::vector<ProjectionInfo> scanProjectionMatrices(const std::uint8_t *mem, std::size_t len,
                                                   std::size_t maxResults = 8);

/** Reads a projection matrix at a known offset; false if it no longer looks like one. */
bool readProjectionMatrix(const std::uint8_t *mem, std::size_t len, std::size_t offset, ProjectionInfo &out);

} // namespace lamium::game
