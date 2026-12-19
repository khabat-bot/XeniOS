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

// Diagnostic probe for the direct camera. The direct camera's writes at the
// offset Mousehook uses stay in memory, but the game never reads them: its
// camera turns with its own angles somewhere else. While the swipe look stick
// turns the game's camera, the probe snapshots one 32 MB chunk of the 512 MB
// physical heap (or of the image) on each poll with the stick pushed, compares
// it on the next poll and logs the adjacent float pairs that changed like a
// pitch/yaw pair (one within +-90, the next within +-360). That finds the
// live camera angles to write instead. Temporary: remove once found.
struct IOSTouchCameraProbe {
  std::vector<uint8_t> snapshot;
  uint32_t snapshot_address = 0;
  bool has_snapshot = false;
  int next_chunk = 0;
  int chunks_compared = 0;
  int pairs_logged = 0;
  int16_t stick_rx = 0;
  int16_t stick_ry = 0;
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
