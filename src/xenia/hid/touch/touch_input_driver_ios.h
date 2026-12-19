/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_HID_TOUCH_INPUT_DRIVER_IOS_H_
#define XENIA_HID_TOUCH_INPUT_DRIVER_IOS_H_

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

#include "xenia/hid/input_driver.h"

namespace xe {
namespace hid {
namespace touch {
class IOSTouchRuntimeModel;
struct IOSTouchCameraBuild;
}  // namespace touch
}  // namespace hid
}  // namespace xe

namespace xe {
namespace hid {
namespace touch {

// HID input driver that surfaces the iOS on-screen touch overlay's resolved
// gamepad state to the emulator.
//
// Lifetime contract for `runtime_model_`:
//   * The IOSTouchRuntimeModel is owned by XeniaViewController on the UIKit
//     main thread (see ios_main_view_controller.mm) and lives for the
//     controller's lifetime, which spans the whole app process.
//   * IOSWindowedAppContext::set_touch_runtime_model() is invoked exactly
//     once by XeniaAppDelegate after the controller is created. The pointer
//     is never re-set or cleared while the driver is alive.
//   * RefreshRuntimeModel() lazily caches the pointer on first use; once
//     cached it never changes. GetState/GetKeystroke read the resolved-state
//     buffer through this pointer; the buffer itself is internally
//     mutex-protected, so cross-thread reads are safe.
//   * If the controller were ever to outlive the driver, dropping the cached
//     pointer to nullptr would also be safe — every consumer re-checks via
//     RefreshRuntimeModel(). The reverse (driver outliving the controller)
//     would be a use-after-free; in the current architecture it cannot happen
//     because the emulator (which owns the driver) is torn down before the
//     UIKit hierarchy.
class TouchInputDriver final : public InputDriver {
 public:
  explicit TouchInputDriver(xe::ui::Window* window, size_t window_z_order);
  ~TouchInputDriver() override;

  X_STATUS Setup() override;

  X_RESULT GetCapabilities(uint32_t user_index, uint32_t flags,
                           X_INPUT_CAPABILITIES* out_caps) override;
  X_RESULT GetState(uint32_t user_index, X_INPUT_STATE* out_state) override;
  X_RESULT SetState(uint32_t user_index, X_INPUT_VIBRATION* vibration) override;
  X_RESULT GetKeystroke(uint32_t user_index, uint32_t flags,
                        X_INPUT_KEYSTROKE* out_keystroke) override;
  InputType GetInputType() const override;
  std::vector<InputDeviceInfo> EnumerateDevices() override;

 private:
  bool IsUserSupported(uint32_t user_index) const;
  bool RefreshRuntimeModel();

  IOSTouchRuntimeModel* runtime_model_ = nullptr;
  // Wall-clock time of the previous GetState poll, used to convert accumulated
  // swipe-look travel into per-frame stick output.
  std::chrono::steady_clock::time_point last_look_poll_time_{};
  bool has_look_poll_time_ = false;
  // Direct camera hook: finger travel is written straight into the game's
  // camera so touch aim does not go through the game's right-stick aim
  // smoothing. The hook is checked against the game's own camera angles first.
  // The swipe-look stick stays on until the check passes, so a build where
  // the hook does not work still turns the camera with the stick.
  enum class DirectCameraState : uint8_t {
    kUnchecked = 0,
    kWorking,
    kFailed,
  };
  DirectCameraState direct_camera_state_ = DirectCameraState::kUnchecked;
  const IOSTouchCameraBuild* direct_camera_build_ = nullptr;
  bool direct_camera_probe_active_ = false;
  bool direct_camera_probe_baseline_ = false;
  int direct_camera_probe_confirm_reads_ = 0;
  std::chrono::steady_clock::time_point direct_camera_probe_start_{};
  float direct_camera_probe_start_yaw_ = 0.0f;
  float direct_camera_probe_start_pitch_ = 0.0f;
  float direct_camera_probe_expected_yaw_ = 0.0f;
  float direct_camera_probe_expected_pitch_ = 0.0f;
  // Last time a nonzero swipe-look stick was published. A probe starts only
  // after the stick has been quiet, so the game's aim smoothing can not move
  // the camera during the check.
  std::chrono::steady_clock::time_point last_swipe_look_stick_time_{};
  bool has_swipe_look_stick_time_ = false;
  std::mutex keystroke_mutex_;
  bool has_keystroke_state_ = false;
  uint64_t last_keystroke_field_ = 0;
  std::deque<X_INPUT_KEYSTROKE> pending_keystrokes_;
};

}  // namespace touch
}  // namespace hid
}  // namespace xe

#endif  // XENIA_HID_TOUCH_INPUT_DRIVER_IOS_H_
