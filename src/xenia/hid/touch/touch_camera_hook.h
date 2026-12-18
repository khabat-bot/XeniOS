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
#include <cstdint>

#include "xenia/hid/touch/touch_layout_ios.h"

namespace xe {
namespace hid {
namespace touch {

// A game whose camera angle can be written directly. The fields are guest
// addresses and offsets for one title update; the title is matched only after
// the cg_fov signature at |cg_fov_address| matches |kCameraCgFovValue|.
struct IOSTouchCameraBuild {
  uint32_t title_id;
  uint32_t cg_fov_address;
  uint32_t base_pointer_address;
  int32_t yaw_offset;
  uint32_t fovscale_address;
};

// ASCII "cg_f", the first four bytes of the game's cg_fov cvar.
inline constexpr uint32_t kCameraCgFovValue = 0x63675F66u;

// Call of Duty: World at War retail title, Title Update 7. The camera stores
// yaw at base + yaw_offset and pitch four bytes before it. The addresses are
// the same ones Xenia Canary Mousehook uses for its CallOfDuty hook.
inline constexpr uint32_t kCallOfDutyWaWTitleId = 0x4156081Cu;
inline constexpr std::array<IOSTouchCameraBuild, 2> kCameraBuilds = {{
    {kCallOfDutyWaWTitleId, 0x82055874u, 0x849355D4u, 0xEAEC,
     0x824DE870u},  // Singleplayer
    {kCallOfDutyWaWTitleId, 0x82012704u, 0x824AEBF0u, 0x9D64,
     0x85914734u},  // Multiplayer
}};

// Scales camera degrees for the game's current cg_fovscale. When zoomed
// (fovscale < 1), the turn speed is reduced by the same FOV factor so the
// reticle moves the same number of screen points per finger point. Values
// outside the valid 0..1 range are treated as unzoomed.
IOSTouchPoint ScaleIOSTouchCameraForFov(IOSTouchPoint degrees, float fovscale);

}  // namespace touch
}  // namespace hid
}  // namespace xe

#endif  // XENIA_HID_TOUCH_CAMERA_HOOK_H_
