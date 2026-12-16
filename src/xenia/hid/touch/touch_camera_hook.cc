/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/hid/touch/touch_camera_hook.h"

namespace xe {
namespace hid {
namespace touch {

IOSTouchPoint ScaleIOSTouchCameraForFov(IOSTouchPoint degrees,
                                         float fovscale) {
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
