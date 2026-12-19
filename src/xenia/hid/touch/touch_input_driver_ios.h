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

#include <cstddef>
#include <cstdint>
#include <deque>
#include <mutex>
#include <vector>

#include "xenia/hid/input_driver.h"
#include "xenia/hid/touch/touch_camera_hook.h"

namespace xe {
namespace hid {
namespace touch {
class IOSTouchRuntimeModel;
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

// Diagnostic probe for the direct camera. On a poll where the swipe look
// stick turns the camera, it snapshots the camera structure and the game's
// writable data pages, and on the next poll logs the floats that the game
// changed. That shows which memory the live camera angles actually sit in.
// Temporary: remove once the camera offset is confirmed.
struct IOSTouchCameraProbe {
  struct Page {
    uint32_t address = 0;
    std::vector<uint8_t> bytes;
  };
  std::vector<Page> pages;
  bool has_snapshot = false;
  int scans = 0;
  int compares = 0;
  int writes_logged = 0;
  int readbacks_logged = 0;
  int stick_logs = 0;
  int16_t stick_rx = 0;
  int16_t stick_ry = 0;
  uint32_t base = 0;
  uint32_t image_base = 0;
  bool pending_readback = false;
};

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
  // The direct camera table for the executable currently running is resolved
  // once; a new title (or the other executable of the same title ID, such as
  // single-player to multiplayer) is a new module pointer.
  const void* camera_hook_module_ = nullptr;
  bool camera_hook_resolved_ = false;
  IOSTouchCameraAddresses camera_hook_addresses_;
  // Last direct camera write result: -1 unknown, 0 not written, 1 written.
  int camera_hook_last_write_ = -1;
  bool camera_hook_logged_target_ = false;
  IOSTouchCameraProbe camera_probe_;
  std::mutex keystroke_mutex_;
  bool has_keystroke_state_ = false;
  uint64_t last_keystroke_field_ = 0;
  std::deque<X_INPUT_KEYSTROKE> pending_keystrokes_;
};

}  // namespace touch
}  // namespace hid
}  // namespace xe

#endif  // XENIA_HID_TOUCH_INPUT_DRIVER_IOS_H_
