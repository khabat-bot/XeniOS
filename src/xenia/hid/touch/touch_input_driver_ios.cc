/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/hid/touch/touch_input_driver_ios.h"

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstring>
#include <utility>

#include "xenia/base/logging.h"
#include "xenia/hid/touch/touch_camera_hook.h"
#include "xenia/hid/touch/touch_input_resolver.h"
#include "xenia/hid/touch/touch_layout_ios.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/memory.h"
#include "xenia/ui/ios/app/windowed_app_context_ios.h"
#include "xenia/ui/virtual_key.h"

namespace xe {
namespace hid {
namespace touch {

namespace {

constexpr uint8_t kTouchTriggerCapability = 0xFF;
constexpr int16_t kTouchThumbCapability = static_cast<int16_t>(0xFFFFu);
constexpr uint8_t kTouchTriggerThreshold = 0x1F;
constexpr int16_t kTouchThumbThreshold = 0x4E00;

constexpr std::array<ui::VirtualKey, 34> kTouchVirtualKeys = {
    ui::VirtualKey::kXInputPadDpadUp,
    ui::VirtualKey::kXInputPadDpadDown,
    ui::VirtualKey::kXInputPadDpadLeft,
    ui::VirtualKey::kXInputPadDpadRight,
    ui::VirtualKey::kXInputPadStart,
    ui::VirtualKey::kXInputPadBack,
    ui::VirtualKey::kXInputPadLThumbPress,
    ui::VirtualKey::kXInputPadRThumbPress,
    ui::VirtualKey::kXInputPadLShoulder,
    ui::VirtualKey::kXInputPadRShoulder,
    ui::VirtualKey::kXInputPadGuide,
    ui::VirtualKey::kNone,
    ui::VirtualKey::kXInputPadA,
    ui::VirtualKey::kXInputPadB,
    ui::VirtualKey::kXInputPadX,
    ui::VirtualKey::kXInputPadY,
    ui::VirtualKey::kXInputPadLTrigger,
    ui::VirtualKey::kXInputPadRTrigger,
    ui::VirtualKey::kXInputPadLThumbUp,
    ui::VirtualKey::kXInputPadLThumbDown,
    ui::VirtualKey::kXInputPadLThumbRight,
    ui::VirtualKey::kXInputPadLThumbLeft,
    ui::VirtualKey::kXInputPadLThumbUpLeft,
    ui::VirtualKey::kXInputPadLThumbUpRight,
    ui::VirtualKey::kXInputPadLThumbDownRight,
    ui::VirtualKey::kXInputPadLThumbDownLeft,
    ui::VirtualKey::kXInputPadRThumbUp,
    ui::VirtualKey::kXInputPadRThumbDown,
    ui::VirtualKey::kXInputPadRThumbRight,
    ui::VirtualKey::kXInputPadRThumbLeft,
    ui::VirtualKey::kXInputPadRThumbUpLeft,
    ui::VirtualKey::kXInputPadRThumbUpRight,
    ui::VirtualKey::kXInputPadRThumbDownRight,
    ui::VirtualKey::kXInputPadRThumbDownLeft,
};

uint64_t TouchAnalogToKeyfield(const IOSTouchResolvedState& state) {
  uint64_t keyfield = 0;
  keyfield |= uint64_t(state.left_trigger > kTouchTriggerThreshold) << 16;
  keyfield |= uint64_t(state.right_trigger > kTouchTriggerThreshold) << 17;

  auto append_thumb = [&keyfield](int16_t thumb_x, int16_t thumb_y,
                                  size_t bit_base) {
    uint64_t up = thumb_y > kTouchThumbThreshold;
    uint64_t down = thumb_y < -kTouchThumbThreshold;
    uint64_t right = thumb_x > kTouchThumbThreshold;
    uint64_t left = thumb_x < -kTouchThumbThreshold;
    if (up && left) {
      up = 0;
      left = 0;
      keyfield |= uint64_t(1) << (bit_base + 4);
    }
    if (up && right) {
      up = 0;
      right = 0;
      keyfield |= uint64_t(1) << (bit_base + 5);
    }
    if (down && right) {
      down = 0;
      right = 0;
      keyfield |= uint64_t(1) << (bit_base + 6);
    }
    if (down && left) {
      down = 0;
      left = 0;
      keyfield |= uint64_t(1) << (bit_base + 7);
    }
    keyfield |= up << bit_base;
    keyfield |= down << (bit_base + 1);
    keyfield |= right << (bit_base + 2);
    keyfield |= left << (bit_base + 3);
  };

  append_thumb(state.thumb_lx, state.thumb_ly, 18);
  append_thumb(state.thumb_rx, state.thumb_ry, 26);
  return keyfield;
}

uint64_t TouchKeystrokeFieldFromState(const IOSTouchResolvedState& state) {
  return uint64_t(state.buttons) | TouchAnalogToKeyfield(state);
}

void ApplyMappedCapabilities(const IOSTouchControlDefinition& control,
                             X_INPUT_CAPABILITIES* out_caps) {
  if (!out_caps) {
    return;
  }
  out_caps->gamepad.buttons =
      uint16_t(out_caps->gamepad.buttons) | control.mapped_buttons;
  out_caps->gamepad.left_trigger = std::max<uint8_t>(
      out_caps->gamepad.left_trigger,
      control.mapped_left_trigger ? kTouchTriggerCapability : 0);
  out_caps->gamepad.right_trigger = std::max<uint8_t>(
      out_caps->gamepad.right_trigger,
      control.mapped_right_trigger ? kTouchTriggerCapability : 0);
}

void ApplyLookCapabilities(X_INPUT_CAPABILITIES* out_caps) {
  if (!out_caps) {
    return;
  }
  out_caps->gamepad.thumb_rx = kTouchThumbCapability;
  out_caps->gamepad.thumb_ry = kTouchThumbCapability;
}

void ApplyMoveCapabilities(X_INPUT_CAPABILITIES* out_caps) {
  if (!out_caps) {
    return;
  }
  out_caps->gamepad.thumb_lx = kTouchThumbCapability;
  out_caps->gamepad.thumb_ly = kTouchThumbCapability;
}

void ApplyActionCapabilities(IOSTouchAction action,
                             X_INPUT_CAPABILITIES* out_caps) {
  IOSTouchControlDefinition mapped_control;
  if (!ConfigureIOSTouchControlAction(action, &mapped_control)) {
    return;
  }
  ApplyMappedCapabilities(mapped_control, out_caps);
}

void ApplyAnalogOutputCapabilities(IOSTouchAnalogOutput output,
                                   X_INPUT_CAPABILITIES* out_caps) {
  switch (output) {
    case IOSTouchAnalogOutput::kLook:
      ApplyLookCapabilities(out_caps);
      break;
    case IOSTouchAnalogOutput::kMove:
      ApplyMoveCapabilities(out_caps);
      break;
    case IOSTouchAnalogOutput::kNone:
    default:
      break;
  }
}

IOSTouchAnalogOutput EffectiveAnalogOutput(IOSTouchAnalogOutput output,
                                           bool legacy_look_enabled) {
  if (output != IOSTouchAnalogOutput::kNone) {
    return output;
  }
  return legacy_look_enabled ? IOSTouchAnalogOutput::kLook
                             : IOSTouchAnalogOutput::kNone;
}

void ApplyControlCapabilities(const IOSTouchControlDefinition& control,
                              X_INPUT_CAPABILITIES* out_caps) {
  switch (control.type) {
    case IOSTouchControlType::kMoveStick:
      if (control.action == IOSTouchAction::kLook) {
        ApplyLookCapabilities(out_caps);
      } else {
        ApplyMoveCapabilities(out_caps);
      }
      break;
    case IOSTouchControlType::kLookSwipeZone:
      if (control.action == IOSTouchAction::kMove) {
        ApplyMoveCapabilities(out_caps);
      } else {
        ApplyLookCapabilities(out_caps);
      }
      break;
    case IOSTouchControlType::kPauseButton:
      break;
    case IOSTouchControlType::kActionButton:
      ApplyMappedCapabilities(control, out_caps);
      ApplyAnalogOutputCapabilities(
          EffectiveAnalogOutput(control.drag_output,
                                control.enables_relative_look),
          out_caps);
      break;
  }

  if (control.secondary_behavior.trigger != IOSTouchInteractionTrigger::kNone) {
    ApplyActionCapabilities(control.secondary_behavior.action, out_caps);
    ApplyAnalogOutputCapabilities(
        EffectiveAnalogOutput(control.secondary_behavior.analog_output,
                              control.secondary_behavior.enables_relative_look),
        out_caps);
  }
}

// Direct camera check. The probe turns the camera by at least this many
// degrees with the swipe-look stick off, then reads the camera angles back.
constexpr float kCameraProbeDegrees = 8.0f;
constexpr float kCameraProbeToleranceDegrees = 3.0f;
constexpr float kCameraProbeRelativeTolerance = 0.35f;
constexpr float kCameraProbeTimeoutSeconds = 0.50f;
// Short wait with the swipe-look stick off before reading the starting camera
// angles, so any aim still left over from the game's stick smoothing has
// stopped before the probe measures the camera.
constexpr float kCameraProbeSettleSeconds = 0.05f;

float WrapAngleDegrees(float degrees) {
  float wrapped = std::fmod(degrees + 180.0f, 360.0f);
  if (wrapped < 0.0f) {
    wrapped += 360.0f;
  }
  return wrapped - 180.0f;
}

const IOSTouchCameraBuild* FindCallOfDutyCameraBuild(
    Memory* memory, uint32_t title_id) {
  if (!memory || title_id != kCallOfDutyWaWTitleId) {
    return nullptr;
  }
  for (const auto& build : kCameraBuilds) {
    if (build.title_id != title_id) {
      continue;
    }
    const auto* signature =
        memory->TranslateVirtual<xe::be<uint32_t>*>(build.cg_fov_address);
    if (signature &&
        static_cast<uint32_t>(*signature) == kCameraCgFovValue) {
      return &build;
    }
  }
  return nullptr;
}

struct CallOfDutyCameraTarget {
  bool valid = false;
  uint32_t yaw_address = 0;
  uint32_t pitch_address = 0;
  float fovscale = 1.0f;
};

// The base pointer is null outside a match (menus, loading), so the caller
// falls back to the swipe-look stick until the camera exists.
bool ResolveCallOfDutyCameraTarget(Memory* memory,
                                   const IOSTouchCameraBuild& build,
                                   CallOfDutyCameraTarget* target) {
  if (!memory || !target) {
    return false;
  }
  const auto* base_pointer =
      memory->TranslateVirtual<xe::be<uint32_t>*>(build.base_pointer_address);
  if (!base_pointer) {
    return false;
  }
  const uint32_t base_address = static_cast<uint32_t>(*base_pointer);
  if (base_address == 0) {
    return false;
  }
  const auto* fovscale_pointer =
      memory->TranslateVirtual<xe::be<float>*>(build.fovscale_address);
  if (!fovscale_pointer) {
    return false;
  }
  target->yaw_address =
      base_address + static_cast<uint32_t>(build.yaw_offset);
  target->pitch_address = target->yaw_address - 4u;
  target->fovscale = static_cast<float>(*fovscale_pointer);
  target->valid = true;
  return true;
}

bool ReadCallOfDutyCameraAngles(Memory* memory,
                                const CallOfDutyCameraTarget& target,
                                float* yaw, float* pitch) {
  if (!memory || !target.valid) {
    return false;
  }
  const auto* yaw_pointer =
      memory->TranslateVirtual<xe::be<float>*>(target.yaw_address);
  const auto* pitch_pointer =
      memory->TranslateVirtual<xe::be<float>*>(target.pitch_address);
  if (!yaw_pointer || !pitch_pointer) {
    return false;
  }
  *yaw = static_cast<float>(*yaw_pointer);
  *pitch = static_cast<float>(*pitch_pointer);
  return true;
}

// Writes the touch rotation straight into the game's camera yaw and pitch,
// the same way Xenia Canary Mousehook does for Call of Duty.
bool ApplyCallOfDutyCameraDelta(Memory* memory,
                                const CallOfDutyCameraTarget& target,
                                const IOSTouchPoint& degrees,
                                IOSTouchPoint* applied_out) {
  if (degrees.x == 0.0f && degrees.y == 0.0f) {
    return false;
  }
  auto* yaw = memory->TranslateVirtual<xe::be<float>*>(target.yaw_address);
  auto* pitch = memory->TranslateVirtual<xe::be<float>*>(target.pitch_address);
  if (!yaw || !pitch) {
    return false;
  }
  const IOSTouchPoint scaled =
      ScaleIOSTouchCameraForFov(degrees, target.fovscale);
  const float yaw_value = static_cast<float>(*yaw);
  const float pitch_value = static_cast<float>(*pitch);
  // A rightward finger swipe turns right (yaw decreases in the camera's
  // coordinate system); a downward swipe looks down.
  *yaw = yaw_value - scaled.x;
  *pitch = pitch_value + scaled.y;
  if (applied_out) {
    *applied_out = scaled;
  }
  return true;
}

}  // namespace

TouchInputDriver::TouchInputDriver(xe::ui::Window* window,
                                   size_t window_z_order)
    : InputDriver(window, window_z_order) {}

TouchInputDriver::~TouchInputDriver() = default;

X_STATUS TouchInputDriver::Setup() {
  RefreshRuntimeModel();
  if (!runtime_model_) {
    XELOGW(
        "iOS touch input driver: runtime model is unavailable during setup;"
        " deferring until first use");
  }
  return X_STATUS_SUCCESS;
}

bool TouchInputDriver::RefreshRuntimeModel() {
  if (runtime_model_) {
    return true;
  }

  auto& app_context =
      static_cast<xe::ui::IOSWindowedAppContext&>(window()->app_context());
  runtime_model_ = app_context.touch_runtime_model();
  return runtime_model_ != nullptr;
}

X_RESULT TouchInputDriver::GetCapabilities(uint32_t user_index, uint32_t flags,
                                           X_INPUT_CAPABILITIES* out_caps) {
  (void)flags;
  if (!out_caps) {
    return X_ERROR_BAD_ARGUMENTS;
  }
  if (!RefreshRuntimeModel() || !IsUserSupported(user_index)) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // Capabilities reflect what the active touch layout can produce, irrespective
  // of whether the gameplay overlay is currently visible. Games sometimes query
  // capabilities up-front (e.g. at title screen, before the user dismisses any
  // launcher chrome and the overlay activates). Gating capabilities on
  // gameplay_enabled previously made the touch driver appear disconnected for
  // those queries, blocking games from pre-configuring their UI for the
  // detected layout. GetState / SetState / GetKeystroke still gate on
  // gameplay_enabled so input only flows when the user is actually playing.
  std::memset(out_caps, 0, sizeof(*out_caps));
  out_caps->type = XINPUT_DEVTYPE_GAMEPAD;
  out_caps->sub_type = XINPUT_DEVSUBTYPE_GAMEPAD;
  out_caps->flags = 0;
  // This runs on emulator threads while the layout editor may be mutating
  // layout().controls on the main thread, so read the published snapshot
  // instead of the live vector.
  auto controls = runtime_model_->LoadControlsSnapshot();
  if (controls) {
    for (const auto& control : *controls) {
      ApplyControlCapabilities(control, out_caps);
    }
  }
  return X_ERROR_SUCCESS;
}

X_RESULT TouchInputDriver::GetState(uint32_t user_index,
                                    X_INPUT_STATE* out_state) {
  if (!out_state) {
    return X_ERROR_BAD_ARGUMENTS;
  }
  if (!RefreshRuntimeModel() || !IsUserSupported(user_index)) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  IOSTouchResolvedState state = runtime_model_->LoadResolvedState();
  std::memset(out_state, 0, sizeof(*out_state));
  out_state->packet_number = state.packet_number;
  // While the overlay is hidden (a controller is in use, or a menu or the
  // layout editor is up), the touch pad stays connected at rest, so games don't
  // see their controller unplugged.
  if (!state.gameplay_enabled) {
    runtime_model_->ResetLookTravel();
    runtime_model_->ConsumeCameraLookDegrees();
    has_look_poll_time_ = false;
    direct_camera_probe_active_ = false;
    direct_camera_probe_baseline_ = false;
    direct_camera_probe_confirm_reads_ = 0;
    return X_ERROR_SUCCESS;
  }
  out_state->gamepad.buttons = state.buttons;
  out_state->gamepad.left_trigger = state.left_trigger;
  out_state->gamepad.right_trigger = state.right_trigger;
  out_state->gamepad.thumb_lx = state.thumb_lx;
  out_state->gamepad.thumb_ly = state.thumb_ly;
  out_state->gamepad.thumb_rx = state.thumb_rx;
  out_state->gamepad.thumb_ry = state.thumb_ry;

  const auto now = std::chrono::steady_clock::now();

  // Direct camera: for a supported Call of Duty build, write finger travel
  // straight into the game's camera. The swipe-look stick goes through the
  // game's aim smoothing, which ramps the turn speed up from zero at the start
  // of each swipe; the camera write turns at once. The hook stays off until a
  // short probe proves the game's camera follows the writes. While the probe
  // runs it turns the swipe-look stick off; if the camera does not follow, the
  // stick stays on for the rest of the session.
  const IOSTouchPoint camera_degrees =
      runtime_model_->ConsumeCameraLookDegrees();
  const auto* ks = kernel::kernel_state();
  Memory* memory = ks ? ks->memory() : nullptr;
  const IOSTouchCameraBuild* camera_build =
      (ks && memory) ? FindCallOfDutyCameraBuild(memory, ks->title_id())
                     : nullptr;
  if (camera_build != direct_camera_build_) {
    direct_camera_build_ = camera_build;
    direct_camera_state_ = DirectCameraState::kUnchecked;
    direct_camera_probe_active_ = false;
    direct_camera_probe_baseline_ = false;
    direct_camera_probe_confirm_reads_ = 0;
  }
  const bool has_camera_degrees =
      camera_degrees.x != 0.0f || camera_degrees.y != 0.0f;
  bool direct_camera_drives_look = false;
  if (camera_build && direct_camera_state_ != DirectCameraState::kFailed) {
    CallOfDutyCameraTarget target;
    const bool has_target =
        ResolveCallOfDutyCameraTarget(memory, *camera_build, &target);
    if (!has_target) {
      // No camera yet (menus, loading): drop any running probe and leave the
      // swipe-look stick alone.
      direct_camera_probe_active_ = false;
      direct_camera_probe_baseline_ = false;
      direct_camera_probe_confirm_reads_ = 0;
    }
    if (direct_camera_state_ == DirectCameraState::kUnchecked && has_target &&
        !direct_camera_probe_active_ && has_camera_degrees) {
      // Start the check on the first look movement. The swipe-look stick is
      // held off from now on so the game's own stick aim cannot move the
      // camera while the check measures it.
      direct_camera_probe_active_ = true;
      direct_camera_probe_baseline_ = true;
      direct_camera_probe_confirm_reads_ = 0;
      direct_camera_probe_start_ = now;
      direct_camera_probe_pending_x_ = 0.0f;
      direct_camera_probe_pending_y_ = 0.0f;
    }
    if (direct_camera_probe_active_ && has_target) {
      float yaw = 0.0f;
      float pitch = 0.0f;
      const bool readable =
          ReadCallOfDutyCameraAngles(memory, target, &yaw, &pitch);
      if (!readable) {
        direct_camera_probe_active_ = false;
        direct_camera_probe_baseline_ = false;
        direct_camera_probe_confirm_reads_ = 0;
      } else if (direct_camera_probe_baseline_) {
        // Once the stick has been off long enough for the game's aim to stop,
        // take the start angles and start counting the rotation this hook
        // writes.
        if (std::chrono::duration<float>(
                now - direct_camera_probe_start_)
                .count() >= kCameraProbeSettleSeconds) {
          direct_camera_probe_start_yaw_ = yaw;
          direct_camera_probe_start_pitch_ = pitch;
          direct_camera_probe_expected_yaw_ = 0.0f;
          direct_camera_probe_expected_pitch_ = 0.0f;
          direct_camera_probe_baseline_ = false;
          direct_camera_probe_start_ = now;
          // Apply the finger travel from the settle wait now, so a short
          // flick that ended during the wait is not lost. This poll's own
          // travel is applied below.
          IOSTouchPoint applied{};
          const IOSTouchPoint pending{direct_camera_probe_pending_x_,
                                      direct_camera_probe_pending_y_};
          if (ApplyCallOfDutyCameraDelta(memory, target, pending, &applied)) {
            direct_camera_probe_expected_yaw_ -= applied.x;
            direct_camera_probe_expected_pitch_ += applied.y;
          }
          direct_camera_probe_pending_x_ = 0.0f;
          direct_camera_probe_pending_y_ = 0.0f;
        } else {
          // Keep the finger travel that arrives while the game drops any aim
          // left over from the stick.
          direct_camera_probe_pending_x_ += camera_degrees.x;
          direct_camera_probe_pending_y_ += camera_degrees.y;
        }
      } else {
        const float actual_yaw =
            WrapAngleDegrees(yaw - direct_camera_probe_start_yaw_);
        const float actual_pitch = pitch - direct_camera_probe_start_pitch_;
        const float expected_yaw =
            WrapAngleDegrees(direct_camera_probe_expected_yaw_);
        const float expected_pitch = direct_camera_probe_expected_pitch_;
        const float expected_magnitude =
            std::max(std::abs(expected_yaw), std::abs(expected_pitch));
        const auto follows = [](float expected, float actual) {
          return std::abs(WrapAngleDegrees(actual - expected)) <=
                 std::max(kCameraProbeToleranceDegrees,
                          std::abs(expected) *
                              kCameraProbeRelativeTolerance);
        };
        const bool follows_yaw =
            std::abs(expected_yaw) >= std::abs(expected_pitch)
                ? follows(expected_yaw, actual_yaw)
                : follows(expected_pitch, actual_pitch);
        const auto fail_probe = [this]() {
          direct_camera_state_ = DirectCameraState::kFailed;
          direct_camera_probe_active_ = false;
          direct_camera_probe_confirm_reads_ = 0;
          XELOGI(
              "iOS touch camera hook: game camera ignored the touch camera "
              "writes; using the swipe-look stick");
        };
        if (direct_camera_probe_confirm_reads_ > 0) {
          // The camera must still hold the angle the hook wrote, after the
          // game had frames to overwrite it.
          if (!follows_yaw) {
            fail_probe();
          } else if (++direct_camera_probe_confirm_reads_ >= 2) {
            direct_camera_state_ = DirectCameraState::kWorking;
            direct_camera_probe_active_ = false;
            direct_camera_probe_confirm_reads_ = 0;
            XELOGI(
                "iOS touch camera hook: game camera follows the touch camera "
                "writes");
          }
        } else if (expected_magnitude >= kCameraProbeDegrees) {
          if (follows_yaw) {
            direct_camera_probe_confirm_reads_ = 1;
          } else {
            fail_probe();
          }
        } else if (std::chrono::duration<float>(
                       now - direct_camera_probe_start_)
                       .count() >= kCameraProbeTimeoutSeconds) {
          // Too little travel to judge. Keep the stick and try on a later
          // swipe instead of holding the stick off.
          direct_camera_probe_active_ = false;
          direct_camera_probe_confirm_reads_ = 0;
        }
      }
    }
    if (direct_camera_state_ == DirectCameraState::kWorking) {
      if (has_target && has_camera_degrees) {
        ApplyCallOfDutyCameraDelta(memory, target, camera_degrees, nullptr);
      }
      direct_camera_drives_look = true;
    } else if (direct_camera_probe_active_ && has_target) {
      if (!direct_camera_probe_baseline_ && has_camera_degrees) {
        IOSTouchPoint applied{};
        if (ApplyCallOfDutyCameraDelta(memory, target, camera_degrees,
                                       &applied)) {
          direct_camera_probe_expected_yaw_ -= applied.x;
          direct_camera_probe_expected_pitch_ += applied.y;
        }
      }
      direct_camera_drives_look = true;
    }
  }
  if (direct_camera_drives_look && state.swipe_look_stick) {
    // Suppress only the swipe-look stick, so touch does not turn the camera
    // twice. A Look Stick (a MoveStick driving the right thumb) still works.
    out_state->gamepad.thumb_rx = 0;
    out_state->gamepad.thumb_ry = 0;
  }

  // Swipe look: deliver the finger travel accumulated since the previous poll
  // as this frame's stick output. Consuming on the sampling side makes the
  // turned angle depend on travel and time, not on how often the overlay
  // published, so low frame rates no longer change the aim rate.
  float look_dt = 0.0f;
  if (has_look_poll_time_) {
    look_dt = std::chrono::duration<float>(now - last_look_poll_time_).count();
  }
  last_look_poll_time_ = now;
  has_look_poll_time_ = true;
  const IOSTouchPoint look = runtime_model_->ConsumeLookTravel(look_dt);
  const int16_t look_rx = TouchAxisFromUnit(look.x);
  const int16_t look_ry = TouchAxisFromUnit(look.y);
  // Keep a larger per-capture output (e.g. a MoveStick configured to drive the
  // right stick from its position) instead of stomping on it.
  if (std::abs(static_cast<int>(look_rx)) >
      std::abs(static_cast<int>(out_state->gamepad.thumb_rx))) {
    out_state->gamepad.thumb_rx = look_rx;
  }
  if (std::abs(static_cast<int>(look_ry)) >
      std::abs(static_cast<int>(out_state->gamepad.thumb_ry))) {
    out_state->gamepad.thumb_ry = look_ry;
  }
  return X_ERROR_SUCCESS;
}

X_RESULT TouchInputDriver::SetState(uint32_t user_index,
                                    X_INPUT_VIBRATION* vibration) {
  if (!vibration) {
    return X_ERROR_BAD_ARGUMENTS;
  }
  if (!RefreshRuntimeModel() || !IsUserSupported(user_index)) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  // Touch has no rumble; accept it like a connected pad.
  return X_ERROR_SUCCESS;
}

X_RESULT TouchInputDriver::GetKeystroke(uint32_t user_index, uint32_t flags,
                                        X_INPUT_KEYSTROKE* out_keystroke) {
  (void)flags;
  if (!out_keystroke) {
    return X_ERROR_BAD_ARGUMENTS;
  }
  if (!RefreshRuntimeModel() || !IsUserSupported(user_index)) {
    return X_ERROR_DEVICE_NOT_CONNECTED;
  }

  std::memset(out_keystroke, 0, sizeof(*out_keystroke));
  IOSTouchResolvedState state = runtime_model_->LoadResolvedState();
  std::lock_guard<std::mutex> lock(keystroke_mutex_);
  if (!state.gameplay_enabled) {
    pending_keystrokes_.clear();
    has_keystroke_state_ = false;
    last_keystroke_field_ = 0;
    return X_ERROR_EMPTY;
  }

  const uint64_t current_field = TouchKeystrokeFieldFromState(state);
  if (!has_keystroke_state_) {
    has_keystroke_state_ = true;
    last_keystroke_field_ = current_field;
  } else if (current_field != last_keystroke_field_) {
    const uint64_t changed_bits = current_field ^ last_keystroke_field_;
    for (size_t bit_index = 0; bit_index < kTouchVirtualKeys.size();
         ++bit_index) {
      const uint64_t bit_mask = uint64_t(1) << bit_index;
      if (!(changed_bits & bit_mask)) {
        continue;
      }
      const ui::VirtualKey virtual_key = kTouchVirtualKeys[bit_index];
      if (virtual_key == ui::VirtualKey::kNone) {
        continue;
      }
      X_INPUT_KEYSTROKE keystroke = {};
      keystroke.virtual_key = uint16_t(virtual_key);
      keystroke.flags = (current_field & bit_mask) ? X_INPUT_KEYSTROKE_KEYDOWN
                                                   : X_INPUT_KEYSTROKE_KEYUP;
      keystroke.user_index =
          user_index == XUserIndexAny ? 0 : uint8_t(user_index);
      pending_keystrokes_.push_back(keystroke);
    }
    last_keystroke_field_ = current_field;
  }

  if (pending_keystrokes_.empty()) {
    return X_ERROR_EMPTY;
  }

  *out_keystroke = pending_keystrokes_.front();
  pending_keystrokes_.pop_front();
  return X_ERROR_SUCCESS;
}

InputType TouchInputDriver::GetInputType() const {
  return InputType::Controller;
}

std::vector<InputDeviceInfo> TouchInputDriver::EnumerateDevices() {
  if (!RefreshRuntimeModel()) {
    return {};
  }

  InputDeviceInfo info = {};
  info.driver_slot = 0;
  info.stable_id = "ios-touch-overlay";
  info.display_name = "Touch Controls";
  info.subtype = XINPUT_DEVSUBTYPE_GAMEPAD;
  info.preferred_slot = 0;
  info.auto_bind = true;
  return {std::move(info)};
}

bool TouchInputDriver::IsUserSupported(uint32_t user_index) const {
  return user_index == 0 || user_index == XUserIndexAny;
}

}  // namespace touch
}  // namespace hid
}  // namespace xe
