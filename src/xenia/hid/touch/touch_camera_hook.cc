/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/hid/touch/touch_camera_hook.h"

#include <algorithm>
#include <cstring>
#include <limits>

namespace xe {
namespace hid {
namespace touch {

namespace {

// The game's cg_fov cvar names, in scan priority order. Mousehook's
// reference cg_fov address points at cg_fovMin in the retail TU7 image
// (Mousehook only checks the first four bytes, "cg_f", which cg_fovMin matches
// too), so the scan looks for cg_fovMin first and falls back to the other
// names only if a build lacks it. Matching the whole name keeps the scan from
// anchoring on unrelated text.
struct CgFovName {
  const char* text;
  size_t length;  // including the NUL
};

constexpr std::array<CgFovName, 3> kCgFovNames = {{
    {"cg_fovMin", sizeof("cg_fovMin")},
    {"cg_fov", sizeof("cg_fov")},
    {"cg_fovScale", sizeof("cg_fovScale")},
}};

bool MatchesCgFovName(const uint8_t* image, size_t image_size, size_t offset) {
  for (const auto& name : kCgFovNames) {
    if (image_size - offset >= name.length &&
        std::memcmp(image + offset, name.text, name.length) == 0) {
      return true;
    }
  }
  return false;
}

bool IsCgFovNameAt(const uint8_t* image, size_t image_size,
                   uint32_t image_base, uint32_t address) {
  if (!image || address < image_base) {
    return false;
  }
  const uint64_t offset = uint64_t(address) - uint64_t(image_base);
  if (offset >= image_size) {
    return false;
  }
  return MatchesCgFovName(image, image_size, static_cast<size_t>(offset));
}

IOSTouchCameraAddresses ResolveForBuild(const uint8_t* image, size_t image_size,
                                        uint32_t image_base,
                                        uint32_t cg_fov_address,
                                        const IOSTouchCameraBuild& build) {
  IOSTouchCameraAddresses addresses;
  if (!image) {
    return addresses;
  }
  if (!IsCgFovNameAt(image, image_size, image_base, cg_fov_address)) {
    return addresses;
  }
  const int64_t shift = int64_t(cg_fov_address) - int64_t(build.cg_fov_address);
  const int64_t base_pointer = int64_t(build.base_pointer_address) + shift;
  const int64_t fovscale = int64_t(build.fovscale_address) + shift;
  const int64_t viewangles =
      build.viewangles_address != 0 ? int64_t(build.viewangles_address) + shift
                                    : 0;
  if (base_pointer <= 0 ||
      base_pointer > std::numeric_limits<uint32_t>::max() || fovscale <= 0 ||
      fovscale > std::numeric_limits<uint32_t>::max() || viewangles < 0 ||
      viewangles > std::numeric_limits<uint32_t>::max()) {
    return addresses;
  }
  addresses.valid = true;
  addresses.cg_fov_address = cg_fov_address;
  addresses.base_pointer_address = static_cast<uint32_t>(base_pointer);
  addresses.yaw_offset = build.yaw_offset;
  addresses.fovscale_address = static_cast<uint32_t>(fovscale);
  addresses.viewangles_address = static_cast<uint32_t>(viewangles);
  addresses.shift = shift;
  addresses.build = &build;
  return addresses;
}

}  // namespace

bool FindIOSTouchCameraCgFov(const uint8_t* image, size_t image_size,
                             uint32_t image_base, uint32_t reference_address,
                             uint32_t* out_address) {
  if (!image || !out_address) {
    return false;
  }
  for (const auto& name : kCgFovNames) {
    uint32_t best_address = 0;
    uint64_t best_distance = std::numeric_limits<uint64_t>::max();
    const uint8_t first_byte = static_cast<uint8_t>(name.text[0]);
    for (size_t offset = 0; offset + name.length <= image_size; ++offset) {
      if (image[offset] != first_byte ||
          std::memcmp(image + offset, name.text, name.length) != 0) {
        continue;
      }
      const uint32_t address = image_base + static_cast<uint32_t>(offset);
      const uint64_t distance =
          address >= reference_address
              ? uint64_t(address) - uint64_t(reference_address)
              : uint64_t(reference_address) - uint64_t(address);
      if (distance < best_distance) {
        best_distance = distance;
        best_address = address;
      }
    }
    if (best_address != 0) {
      *out_address = best_address;
      return true;
    }
  }
  return false;
}

IOSTouchCameraAddresses ResolveIOSTouchCameraBuild(
    const uint8_t* image, size_t image_size, uint32_t image_base,
    uint64_t module_hash, const IOSTouchCameraBuild& build) {
  // A cg_f name is normally at the reference address: no scan is needed for
  // the build the table was written for.
  if (IsCgFovNameAt(image, image_size, image_base, build.cg_fov_address)) {
    return ResolveForBuild(image, image_size, image_base, build.cg_fov_address,
                           build);
  }
  // A build from the table with the same code (another region, say) keeps the
  // reference layout even when its module hash is not listed.
  (void)module_hash;
  uint32_t cg_fov_address = 0;
  if (!FindIOSTouchCameraCgFov(image, image_size, image_base,
                               build.cg_fov_address, &cg_fov_address)) {
    return IOSTouchCameraAddresses{};
  }
  return ResolveForBuild(image, image_size, image_base, cg_fov_address, build);
}

IOSTouchCameraAddresses ResolveIOSTouchCameraAddresses(const uint8_t* image,
                                                       size_t image_size,
                                                       uint32_t image_base,
                                                       uint64_t module_hash) {
  if (!image) {
    return IOSTouchCameraAddresses{};
  }

  // A module hash from the game-patches database picks the single-player or
  // multiplayer table directly, so a moved data section cannot select the
  // wrong camera structure.
  for (const auto& build : kCameraBuilds) {
    if (std::find(build.module_hashes.begin(), build.module_hashes.end(),
                  module_hash) == build.module_hashes.end()) {
      continue;
    }
    return ResolveIOSTouchCameraBuild(image, image_size, image_base,
                                      module_hash, build);
  }

  // Unknown build: use the table whose reference is nearest the image's
  // cg_fov name.
  uint32_t cg_fov_address = 0;
  if (!FindIOSTouchCameraCgFov(image, image_size, image_base,
                               kCameraBuilds[0].cg_fov_address,
                               &cg_fov_address)) {
    return IOSTouchCameraAddresses{};
  }
  const IOSTouchCameraBuild* nearest = nullptr;
  uint64_t nearest_distance = std::numeric_limits<uint64_t>::max();
  for (const auto& build : kCameraBuilds) {
    const uint64_t distance =
        cg_fov_address >= build.cg_fov_address
            ? uint64_t(cg_fov_address) - uint64_t(build.cg_fov_address)
            : uint64_t(build.cg_fov_address) - uint64_t(cg_fov_address);
    if (distance < nearest_distance) {
      nearest_distance = distance;
      nearest = &build;
    }
  }
  if (!nearest) {
    return IOSTouchCameraAddresses{};
  }
  return ResolveForBuild(image, image_size, image_base, cg_fov_address,
                         *nearest);
}

IOSTouchPoint ScaleIOSTouchCameraForFov(IOSTouchPoint degrees, float fovscale) {
  if (!(fovscale > 0.0f) || fovscale > 1.0f) {
    fovscale = 1.0f;
  }
  // Match Mousehook's fov_sensitivity (0.9): mostly proportional to the FOV,
  // with a little of the unzoomed speed kept for very narrow zoom levels.
  constexpr float kFovSensitivity = 0.9f;
  const float scale = (1.0f - kFovSensitivity) * fovscale * fovscale +
                      kFovSensitivity * fovscale;
  return {degrees.x * scale, degrees.y * scale};
}

}  // namespace touch
}  // namespace hid
}  // namespace xe
