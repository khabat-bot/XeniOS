/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_HID_TOUCH_CAMERA_HOOK_H_
#define XENIA_HID_TOUCH_CAMERA_HOOK_H_

#include <array>
#include <cstddef>
#include <cstdint>

#include "xenia/hid/touch/touch_layout_ios.h"

namespace xe {
namespace hid {
namespace touch {

// A game whose camera angle can be written directly. The addresses are for a
// reference build of the title: the image is scanned for the game's cg_fov
// cvar names, and the difference between the one anchoring the reference and
// its reference address is applied to the camera addresses. This keeps the
// hook working when a title update moves the game's data section, without
// changing the layout assumed by the camera structure. Mousehook's
// |cg_fov_address| points at the cg_fovMin name in the retail image (it only
// checks the first four bytes, "cg_f"), so the scan accepts cg_fovMin,
// cg_fov and cg_fovScale.
//
// |viewangles_address| is the camera yaw in the image's data section, in
// degrees; pitch is the float right before it and the game's 3x3 view axis
// follows it. The game keeps the same view angles in more than one place
// (behind Mousehook's |base_pointer_address| + |yaw_offset| and in copies
// in its camera block and heap state), so the touch camera writes the
// rotation to every copy it finds. A build with viewangles_address also
// writes the view angles in the image; a build without one only writes at
// |base_pointer_address| + |yaw_offset|.
struct IOSTouchCameraBuild {
  const char* name;
  uint32_t cg_fov_address;
  uint32_t base_pointer_address;
  int32_t yaw_offset;
  uint32_t fovscale_address;
  uint32_t viewangles_address;
  std::array<uint64_t, 2> module_hashes;
};

// Call of Duty: World at War, retail single-player and multiplayer. The
// reference addresses are the TU7 ones from Xenia Canary Mousehook; the
// single-player viewangles address is the retail image's live camera yaw,
// right before the cg_fovScale value. The module hashes are the TU7 and TU0
// ones from the game-patches database: they choose the single-player or
// multiplayer camera table when the title version is known.
inline constexpr uint32_t kCallOfDutyWaWTitleId = 0x4156081Cu;
inline constexpr std::array<IOSTouchCameraBuild, 2> kCameraBuilds = {{
    {"Call of Duty: World at War (single-player)",
     0x82055874u,
     0x849355D4u,
     0xEAEC,
     0x824DE870u,
     0x824DE844u,
     {0xA9B2C3C903AF90EEULL, 0x0BDCF02C29127A3DULL}},
    {"Call of Duty: World at War (multiplayer)",
     0x82012704u,
     0x824AEBF0u,
     0x9D64,
     0x85914734u,
     0u,
     {0x56E69D05A9F15D2BULL, 0xD6558E4102CC32D6ULL}},
}};

// The camera addresses for the running title, after following the cg_fov
// name in its image if the data moved.
struct IOSTouchCameraAddresses {
  bool valid = false;
  uint32_t cg_fov_address = 0;
  uint32_t base_pointer_address = 0;
  int32_t yaw_offset = 0;
  uint32_t fovscale_address = 0;
  uint32_t viewangles_address = 0;
  int64_t shift = 0;
  const IOSTouchCameraBuild* build = nullptr;
};

// Finds the game's cg_fov cvar name in an image, trying cg_fovMin first, and
// gives the address nearest the reference. Returns false when none is in the
// image.
bool FindIOSTouchCameraCgFov(const uint8_t* image, size_t image_size,
                             uint32_t image_base, uint32_t reference_address,
                             uint32_t* out_address);

// Resolves the camera addresses for one reference build. When a cg_f name is
// already at the reference address the shift is zero and no scan is needed;
// otherwise the nearest cg_f name moves every address by the same amount.
IOSTouchCameraAddresses ResolveIOSTouchCameraBuild(
    const uint8_t* image, size_t image_size, uint32_t image_base,
    uint64_t module_hash, const IOSTouchCameraBuild& build);

// Resolves the addresses for the running image. A known module hash selects
// the single-player or multiplayer table first; without one, the table whose
// cg_fov reference lies nearest the image's cg_fov name is used.
IOSTouchCameraAddresses ResolveIOSTouchCameraAddresses(const uint8_t* image,
                                                       size_t image_size,
                                                       uint32_t image_base,
                                                       uint64_t module_hash);

// Scales camera degrees for the game's current cg_fovscale. When zoomed
// (fovscale < 1), the turn speed is reduced by the same FOV factor so the
// reticle moves the same number of screen points per finger point. Values
// outside the valid 0..1 range are treated as unzoomed.
IOSTouchPoint ScaleIOSTouchCameraForFov(IOSTouchPoint degrees, float fovscale);

}  // namespace touch
}  // namespace hid
}  // namespace xe

#endif  // XENIA_HID_TOUCH_CAMERA_HOOK_H_
