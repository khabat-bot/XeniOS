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
#include <cmath>
#include <cstring>
#include <utility>
#include <vector>

#include "xenia/base/logging.h"
#include "xenia/cpu/xex_module.h"
#include "xenia/hid/touch/touch_camera_hook.h"
#include "xenia/hid/touch/touch_layout_ios.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/user_module.h"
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

IOSTouchCameraAddresses ResolveCallOfDutyCameraHook(Memory* memory,
                                                    kernel::KernelState* ks,
                                                    uint64_t* out_module_hash) {
  if (out_module_hash) {
    *out_module_hash = 0;
  }
  if (!memory || !ks) {
    return IOSTouchCameraAddresses{};
  }
  auto module = ks->GetExecutableModule();
  if (!module ||
      module->module_format() != kernel::UserModule::kModuleFormatXex) {
    return IOSTouchCameraAddresses{};
  }
  const uint64_t module_hash = module->hash().value_or(0);
  if (out_module_hash) {
    *out_module_hash = module_hash;
  }
  const uint32_t title_id = ks->title_id();
  bool known_hash = false;
  for (const auto& build : kCameraBuilds) {
    if (std::find(build.module_hashes.begin(), build.module_hashes.end(),
                  module_hash) != build.module_hashes.end()) {
      known_hash = true;
      break;
    }
  }
  if (title_id != kCallOfDutyWaWTitleId && !known_hash) {
    return IOSTouchCameraAddresses{};
  }
  auto* xex = module->xex_module();
  if (!xex) {
    return IOSTouchCameraAddresses{};
  }
  const uint32_t image_base = xex->base_address();
  const uint32_t image_size = xex->image_size();
  if (!image_base || !image_size) {
    return IOSTouchCameraAddresses{};
  }
  const uint8_t* image = memory->TranslateVirtual<const uint8_t*>(image_base);
  if (!image) {
    return IOSTouchCameraAddresses{};
  }
  IOSTouchCameraAddresses resolved = ResolveIOSTouchCameraAddresses(
      image, image_size, image_base, module_hash);
  if (!resolved.valid) {
    return resolved;
  }
  // The camera angles, the pointer to Mousehook's camera structure and the
  // fovscale must still be mapped after following the cg_fov name; a
  // different title update can move them out of the image.
  if (!memory->LookupHeap(resolved.fovscale_address)) {
    return IOSTouchCameraAddresses{};
  }
  if (resolved.viewangles_address != 0) {
    if (!memory->LookupHeap(resolved.viewangles_address) ||
        !memory->LookupHeap(resolved.viewangles_address - 4u)) {
      return IOSTouchCameraAddresses{};
    }
  } else if (!memory->LookupHeap(resolved.base_pointer_address)) {
    return IOSTouchCameraAddresses{};
  }
  return resolved;
}

// A pair of floats holding the game's camera yaw and pitch, in degrees. The
// game keeps the same view angles in several places: the view angles in the
// image (when the build lists them), Mousehook's camera structure behind its
// base pointer, and a second copy of the angle pair in a heap allocation
// that turned with its right-stick look.
struct IOSTouchCameraAngleTarget {
  uint32_t yaw_address = 0;
  uint32_t pitch_address = 0;
};

// The second heap copy of the camera angles sits this far after Mousehook's
// yaw: the right-stick look probe found the two heap angle pairs at
// 0xB41A379C and 0xB47EBE2C in one run, 0x648690 apart. A candidate only
// takes a write when it still holds the live camera angles, so a moved
// allocation is left alone.
constexpr uint32_t kCameraHeapCopyDistance = 0x648690;

// Blocks around the image view angles and Mousehook's pointer where the
// right-stick look probe found the game's own camera angle copies changing.
constexpr uint32_t kCameraImageScanBefore = 0x44;
constexpr uint32_t kCameraImageScanSize = 0x140;
constexpr uint32_t kCameraPointerScanBefore = 0x100;
constexpr uint32_t kCameraPointerScanSize = 0x200;

bool CameraAngleTargetMapped(Memory* memory,
                             const IOSTouchCameraAngleTarget& target) {
  return memory && target.yaw_address && target.pitch_address &&
         memory->LookupHeap(target.yaw_address) &&
         memory->LookupHeap(target.pitch_address);
}

bool ReadCameraAngleTarget(Memory* memory,
                           const IOSTouchCameraAngleTarget& target,
                           float* out_yaw, float* out_pitch) {
  if (!CameraAngleTargetMapped(memory, target)) {
    return false;
  }
  const auto* yaw =
      memory->TranslateVirtual<const xe::be<float>*>(target.yaw_address);
  const auto* pitch =
      memory->TranslateVirtual<const xe::be<float>*>(target.pitch_address);
  if (!yaw || !pitch) {
    return false;
  }
  const float yaw_value = static_cast<float>(*yaw);
  const float pitch_value = static_cast<float>(*pitch);
  if (!std::isfinite(yaw_value) || !std::isfinite(pitch_value)) {
    return false;
  }
  if (out_yaw) {
    *out_yaw = yaw_value;
  }
  if (out_pitch) {
    *out_pitch = pitch_value;
  }
  return true;
}

// Writes absolute camera angles to one angle pair.
bool WriteCameraAngleTarget(Memory* memory,
                            const IOSTouchCameraAngleTarget& target,
                            float yaw_value, float pitch_value) {
  if (!CameraAngleTargetMapped(memory, target)) {
    return false;
  }
  auto* yaw = memory->TranslateVirtual<xe::be<float>*>(target.yaw_address);
  auto* pitch = memory->TranslateVirtual<xe::be<float>*>(target.pitch_address);
  if (!yaw || !pitch) {
    return false;
  }
  *yaw = yaw_value;
  *pitch = pitch_value;
  return true;
}

// Wraps a yaw angle into (-180, 180], the range the game keeps its view
// angles in.
float WrapCameraYaw(float yaw) {
  yaw = std::fmod(yaw + 180.0f, 360.0f);
  if (yaw <= 0.0f) {
    yaw += 360.0f;
  }
  return yaw - 180.0f;
}

float ClampCameraPitch(float pitch) {
  return std::clamp(pitch, -89.0f, 89.0f);
}

// Shortest distance between two yaw angles, in degrees.
float CameraYawDistance(float a, float b) {
  return std::fabs(std::remainder(a - b, 360.0f));
}

void AddCameraAngleTarget(
    std::vector<IOSTouchCameraAngleTarget>* targets,
    const IOSTouchCameraAngleTarget& target) {
  for (const auto& existing : *targets) {
    if (existing.yaw_address == target.yaw_address ||
        existing.pitch_address == target.pitch_address) {
      return;
    }
  }
  targets->push_back(target);
}

bool CameraAngleValuesClose(float a, float b, float tolerance) {
  const float difference = std::fabs(a - b);
  return difference <= tolerance ||
         std::fabs(difference - 360.0f) <= tolerance;
}

// The two heap angle copies the right-stick look probe found changing with
// the stick, 0xB41A379C and 0xB47EBE2C in one run. A candidate only takes
// a write when both floats still match the live camera angles, so a moved
// allocation is left alone.
constexpr std::array<std::pair<uint32_t, uint32_t>, 2>
    kCameraHeapScanRanges = {{
        {0xB41A369Cu, 0x200u},
        {0xB47EBD2Cu, 0x200u},
    }};

// Finds float pairs in [start, start + size) that hold the game's current
// pitch and yaw, in either order. Only pairs matching both angles are added.
void ScanCameraAngleCopies(Memory* memory, uint32_t start, uint32_t size,
                           float pitch, float yaw,
                           std::vector<IOSTouchCameraAngleTarget>* targets) {
  if (!memory || size < 8) {
    return;
  }
  const uint32_t end = start + size;
  if (end < start || !memory->LookupHeap(start) ||
      !memory->LookupHeap(end - 4)) {
    return;
  }
  auto close = [](float a, float b, float tolerance) {
    const float difference = std::fabs(a - b);
    return difference <= tolerance ||
           std::fabs(difference - 360.0f) <= tolerance;
  };
  auto pitch_like = [](float value) {
    return std::isfinite(value) && value >= -89.5f && value <= 89.5f;
  };
  for (uint32_t address = start; address + 8 <= end; address += 4) {
    const auto* values =
        memory->TranslateVirtual<const xe::be<float>*>(address);
    if (!values) {
      continue;
    }
    const float first = static_cast<float>(values[0]);
    const float second = static_cast<float>(values[1]);
    if (!std::isfinite(first) || !std::isfinite(second) ||
        std::fpclassify(first) == FP_SUBNORMAL ||
        std::fpclassify(second) == FP_SUBNORMAL) {
      continue;
    }
    if (pitch_like(first) && close(first, pitch, 2.0f) &&
        close(second, yaw, 4.0f)) {
      AddCameraAngleTarget(targets, {address + 4u, address});
    } else if (pitch_like(second) && close(second, pitch, 2.0f) &&
               close(first, yaw, 4.0f)) {
      AddCameraAngleTarget(targets, {address, address + 4u});
    }
  }
}

// Adds the heap angle copy at |yaw_address| (pitch is the float before it)
// if it still holds the live camera angles. A moved allocation or a
// different pair of floats is left alone.
void TryAddCameraAngleCopy(Memory* memory, uint32_t yaw_address, float pitch,
                           float yaw,
                           std::vector<IOSTouchCameraAngleTarget>* targets) {
  if (yaw_address < 4u) {
    return;
  }
  const IOSTouchCameraAngleTarget target{yaw_address, yaw_address - 4u};
  float copy_yaw = 0.0f;
  float copy_pitch = 0.0f;
  if (!ReadCameraAngleTarget(memory, target, &copy_yaw, &copy_pitch)) {
    return;
  }
  if (std::fabs(copy_pitch) > 90.0f ||
      !CameraAngleValuesClose(copy_pitch, pitch, 2.0f) ||
      !CameraAngleValuesClose(copy_yaw, yaw, 4.0f)) {
    return;
  }
  AddCameraAngleTarget(targets, target);
}

// Collects every pair that holds the game's camera angles: the image view
// angles for builds that list them, the camera structure behind
// Mousehook's base pointer, and the second heap copy. The first mapped
// target is the live view angles the heap copy is matched against;
// |out_yaw| and |out_pitch| are those current angles.
bool CollectCallOfDutyCameraAngleTargets(
    Memory* memory, const IOSTouchCameraAddresses& camera,
    std::vector<IOSTouchCameraAngleTarget>* targets, float* out_yaw,
    float* out_pitch) {
  targets->clear();
  if (!memory) {
    return false;
  }
  IOSTouchCameraAngleTarget image_target;
  if (camera.viewangles_address != 0) {
    image_target = {camera.viewangles_address,
                    camera.viewangles_address - 4u};
    if (CameraAngleTargetMapped(memory, image_target)) {
      AddCameraAngleTarget(targets, image_target);
    } else {
      image_target = {};
    }
  }
  IOSTouchCameraAngleTarget pointer_target;
  if (const auto* base_pointer =
          memory->TranslateVirtual<const xe::be<uint32_t>*>(
              camera.base_pointer_address)) {
    const uint32_t base_address = static_cast<uint32_t>(*base_pointer);
    if (base_address != 0) {
      const uint32_t yaw_address =
          base_address + static_cast<uint32_t>(camera.yaw_offset);
      pointer_target = {yaw_address, yaw_address - 4u};
      if (CameraAngleTargetMapped(memory, pointer_target)) {
        AddCameraAngleTarget(targets, pointer_target);
      } else {
        pointer_target = {};
      }
    }
  }
  const IOSTouchCameraAngleTarget primary =
      image_target.yaw_address ? image_target : pointer_target;
  float yaw_value = 0.0f;
  float pitch_value = 0.0f;
  if (!primary.yaw_address ||
      !ReadCameraAngleTarget(memory, primary, &yaw_value, &pitch_value)) {
    return false;
  }
  if (out_yaw) {
    *out_yaw = yaw_value;
  }
  if (out_pitch) {
    *out_pitch = pitch_value;
  }
  if (image_target.yaw_address) {
    ScanCameraAngleCopies(memory,
                          image_target.yaw_address - kCameraImageScanBefore,
                          kCameraImageScanSize, pitch_value, yaw_value,
                          targets);
  }
  if (pointer_target.yaw_address) {
    ScanCameraAngleCopies(memory,
                          pointer_target.yaw_address -
                              kCameraPointerScanBefore,
                          kCameraPointerScanSize, pitch_value, yaw_value,
                          targets);
    TryAddCameraAngleCopy(memory,
                          pointer_target.yaw_address + kCameraHeapCopyDistance,
                          pitch_value, yaw_value, targets);
  }
  for (const auto& range : kCameraHeapScanRanges) {
    ScanCameraAngleCopies(memory, range.first, range.second, pitch_value,
                          yaw_value, targets);
  }
  return true;
}

// Logs where the camera angles are and every copy found before the first
// camera write, so a wrong table, a moved camera structure or a missing
// copy shows up in the log.
void LogCallOfDutyCameraTarget(Memory* memory,
                               const IOSTouchCameraAddresses& camera) {
  if (!memory) {
    return;
  }
  std::vector<IOSTouchCameraAngleTarget> targets;
  float yaw = 0.0f;
  float pitch = 0.0f;
  const bool ready = CollectCallOfDutyCameraAngleTargets(
      memory, camera, &targets, &yaw, &pitch);
  const auto* base_pointer = memory->TranslateVirtual<const xe::be<uint32_t>*>(
      camera.base_pointer_address);
  const uint32_t base_address =
      base_pointer ? static_cast<uint32_t>(*base_pointer) : 0;
  const auto* fovscale_pointer =
      memory->TranslateVirtual<xe::be<float>*>(camera.fovscale_address);
  const float fovscale =
      fovscale_pointer ? static_cast<float>(*fovscale_pointer) : 0.0f;
  XELOGI(
      "iOS touch camera: viewangles {:08X}, base {:08X} -> {:08X}, fovscale "
      "{} ({:08X}), {} target(s), yaw {}, pitch {}",
      camera.viewangles_address, camera.base_pointer_address, base_address,
      fovscale, camera.fovscale_address, targets.size(), yaw, pitch);
  if (!ready) {
    XELOGI("iOS touch camera: camera angles are not mapped");
    return;
  }
  const size_t log_count = std::min<size_t>(targets.size(), 8);
  for (size_t i = 0; i < log_count; ++i) {
    float target_yaw = 0.0f;
    float target_pitch = 0.0f;
    const bool read = ReadCameraAngleTarget(memory, targets[i], &target_yaw,
                                            &target_pitch);
    XELOGI(
        "iOS touch camera target {}: yaw {:08X}, pitch {:08X}, yaw {}, pitch "
        "{}",
        i, targets[i].yaw_address, targets[i].pitch_address,
        read ? target_yaw : 0.0f, read ? target_pitch : 0.0f);
  }
}

// Writes the camera's view axis (the forward, left and up rows the game
// builds from its view angles) so the rendered camera turns with the direct
// camera even while the game's own look code sits idle: with the swipe look
// stick held at rest the game only updates its angles, not this matrix.
// The layout was read off the game: at yaw only, the rows are
// (cos, sin, 0), (-sin, cos, 0), (0, 0, 1).
void WriteCallOfDutyCameraAxis(Memory* memory,
                               const IOSTouchCameraAddresses& camera,
                               float pitch_degrees, float yaw_degrees) {
  if (!memory || camera.viewangles_address == 0) {
    return;
  }
  const uint32_t axis_address = camera.viewangles_address + 8u;
  if (!memory->LookupHeap(axis_address) ||
      !memory->LookupHeap(axis_address + 32u)) {
    return;
  }
  auto* axis = memory->TranslateVirtual<xe::be<float>*>(axis_address);
  if (!axis) {
    return;
  }
  constexpr float kDegreesToRadians = 0.017453292519943295f;
  const float yaw = yaw_degrees * kDegreesToRadians;
  const float pitch = pitch_degrees * kDegreesToRadians;
  const float cy = std::cos(yaw);
  const float sy = std::sin(yaw);
  const float cp = std::cos(pitch);
  const float sp = std::sin(pitch);
  // Forward.
  axis[0] = cp * cy;
  axis[1] = cp * sy;
  axis[2] = -sp;
  // Left: the game keeps this row the other way round from Quake's right.
  axis[3] = -sy;
  axis[4] = cy;
  axis[5] = 0.0f;
  // Up.
  axis[6] = sp * cy;
  axis[7] = sp * sy;
  axis[8] = cp;
}

// Drives the game's camera from the touch finger travel. The game only
// refreshes its rendered camera while the right stick has input, and its own
// stick look has a dead zone, smoothing and a slow reversal. Keep the swipe
// look stick on so the game runs its camera update, but hold the view angles
// as absolute touch angles: the finger travel is added once to the stored
// angles and the result is written to every camera angle copy each poll, so
// the game's own stick turn is overwritten on the next poll instead of
// accumulating. While touch look is idle the camera is left to the game, and
// the angles are picked up fresh when touch look moves again. Returns false
// when the camera is not available right now (a menu, say) or touch look is
// not moving the camera. |out_target_ready| is true whenever the camera
// angles can be written right now, even with no touch look motion.
bool DriveCallOfDutyCamera(Memory* memory,
                           const IOSTouchCameraAddresses& camera,
                           const IOSTouchPoint& degrees, bool touch_look_active,
                           bool* camera_direct_active,
                           float* camera_direct_yaw,
                           float* camera_direct_pitch,
                           bool* out_target_ready) {
  if (out_target_ready) {
    *out_target_ready = false;
  }
  if (!memory || !camera_direct_active || !camera_direct_yaw ||
      !camera_direct_pitch) {
    return false;
  }
  std::vector<IOSTouchCameraAngleTarget> targets;
  float live_yaw = 0.0f;
  float live_pitch = 0.0f;
  if (!CollectCallOfDutyCameraAngleTargets(memory, camera, &targets, &live_yaw,
                                           &live_pitch)) {
    *camera_direct_active = false;
    return false;
  }
  const auto* fovscale_pointer =
      memory->TranslateVirtual<const xe::be<float>*>(camera.fovscale_address);
  if (!fovscale_pointer) {
    return false;
  }
  if (out_target_ready) {
    *out_target_ready = true;
  }
  if (!touch_look_active) {
    *camera_direct_active = false;
    return false;
  }
  const float fovscale = static_cast<float>(*fovscale_pointer);
  const IOSTouchPoint scaled = ScaleIOSTouchCameraForFov(degrees, fovscale);
  if (!*camera_direct_active) {
    *camera_direct_yaw = WrapCameraYaw(live_yaw);
    *camera_direct_pitch = ClampCameraPitch(live_pitch);
    *camera_direct_active = true;
  } else if (degrees.x == 0.0f && degrees.y == 0.0f) {
    // While the finger is still, a camera move is the game's own (a cutscene
    // or a respawn): follow it instead of pinning the old angles.
    if (CameraYawDistance(live_yaw, *camera_direct_yaw) > 15.0f ||
        std::fabs(live_pitch - *camera_direct_pitch) > 10.0f) {
      *camera_direct_yaw = WrapCameraYaw(live_yaw);
      *camera_direct_pitch = ClampCameraPitch(live_pitch);
    }
  }
  // A rightward finger swipe turns right (yaw decreases in the camera's
  // coordinate system); a downward swipe looks down.
  *camera_direct_yaw = WrapCameraYaw(*camera_direct_yaw - scaled.x);
  *camera_direct_pitch = ClampCameraPitch(*camera_direct_pitch + scaled.y);
  const float yaw = *camera_direct_yaw;
  const float pitch = *camera_direct_pitch;

  bool wrote_any = false;
  bool wrote_image_angles = false;
  const IOSTouchCameraAngleTarget primary = targets.front();
  uint32_t pointer_yaw_address = 0;
  if (const auto* base_pointer =
          memory->TranslateVirtual<const xe::be<uint32_t>*>(
              camera.base_pointer_address)) {
    const uint32_t base_address = static_cast<uint32_t>(*base_pointer);
    if (base_address != 0) {
      pointer_yaw_address =
          base_address + static_cast<uint32_t>(camera.yaw_offset);
    }
  }
  for (const auto& target : targets) {
    if (target.yaw_address != primary.yaw_address &&
        target.yaw_address != pointer_yaw_address) {
      // Only write a copy that still holds the game's camera angles, so a
      // scanned pair of floats is left alone when the allocation moved.
      float target_yaw = 0.0f;
      float target_pitch = 0.0f;
      if (!ReadCameraAngleTarget(memory, target, &target_yaw, &target_pitch) ||
          std::fabs(target_pitch) > 90.0f ||
          CameraYawDistance(target_yaw, live_yaw) > 15.0f ||
          std::fabs(target_pitch - live_pitch) > 10.0f) {
        continue;
      }
    }
    if (!WriteCameraAngleTarget(memory, target, yaw, pitch)) {
      continue;
    }
    wrote_any = true;
    if (camera.viewangles_address != 0 &&
        target.yaw_address == camera.viewangles_address) {
      wrote_image_angles = true;
    }
  }
  if (wrote_image_angles) {
    WriteCallOfDutyCameraAxis(memory, camera, pitch, yaw);
  }
  return wrote_any;
}

// --- Temporary camera probe ------------------------------------------------
//
// The direct camera writes the live camera angles in the image: yaw at
// 0x824DE844, pitch at 0x824DE840, with the 3x3 view axis right after them.
// The probe checks that the writes stick: on every poll it compares the
// image block around Mousehook's fovscale with the previous poll, and while
// the swipe look stick is pushed it logs every float that changed and the
// stick. A camera angle the game overwrites shows up here changing without
// a write of ours. Temporary: remove once the direct camera works.

constexpr int32_t kCameraProbeMinStick = 1000;
constexpr int kCameraProbeMaxLogs = 400;

float CameraProbeReadFloat(const uint8_t* bytes) {
  float value;
  std::memcpy(&value, bytes, sizeof(value));
  return xe::byte_swap(value);
}

void ProbeCallOfDutyCamera(Memory* memory, kernel::KernelState* ks,
                           const IOSTouchCameraAddresses& camera,
                           IOSTouchCameraProbe* probe, int16_t stick_rx,
                           int16_t stick_ry) {
  (void)ks;
  if (!memory || !camera.valid || !probe) {
    return;
  }
  if (probe->ranges.empty()) {
    constexpr uint32_t kImageRangeBeforeFovscale = 0x70;
    constexpr uint32_t kImageRangeSize = 0x140;
    if (camera.fovscale_address < kImageRangeBeforeFovscale) {
      return;
    }
    probe->ranges.resize(1);
    probe->ranges[0].address =
        camera.fovscale_address - kImageRangeBeforeFovscale;
    probe->ranges[0].size = kImageRangeSize;
  }
  const bool previous_stick_pushed =
      std::abs(int32_t(probe->last_stick_rx)) >= kCameraProbeMinStick ||
      std::abs(int32_t(probe->last_stick_ry)) >= kCameraProbeMinStick;
  int changed = 0;
  for (auto& range : probe->ranges) {
    if (!range.address || range.size < 4 ||
        !memory->LookupHeap(range.address) ||
        !memory->LookupHeap(range.address + range.size - 4)) {
      range.primed = false;
      range.last.clear();
      continue;
    }
    const auto* data = memory->TranslateVirtual<const uint8_t*>(range.address);
    if (!data) {
      range.primed = false;
      range.last.clear();
      continue;
    }
    if (!range.primed || range.last.size() != range.size) {
      range.last.assign(data, data + range.size);
      range.primed = true;
      continue;
    }
    if (previous_stick_pushed) {
      for (uint32_t offset = 0; offset + 4 <= range.size; offset += 4) {
        uint32_t old_bits = 0;
        uint32_t new_bits = 0;
        std::memcpy(&old_bits, range.last.data() + offset, 4);
        std::memcpy(&new_bits, data + offset, 4);
        if (old_bits == new_bits) {
          continue;
        }
        const float old_value =
            CameraProbeReadFloat(range.last.data() + offset);
        const float new_value = CameraProbeReadFloat(data + offset);
        if (!std::isfinite(old_value) || !std::isfinite(new_value)) {
          continue;
        }
        changed++;
        if (probe->logs < kCameraProbeMaxLogs) {
          probe->logs++;
          XELOGI("iOS touch camera probe: watch {:08X} {} -> {}",
                 range.address + offset, old_value, new_value);
        }
      }
    }
    std::memcpy(range.last.data(), data, range.size);
  }
  if (previous_stick_pushed && changed > 0 &&
      probe->logs < kCameraProbeMaxLogs) {
    probe->logs++;
    XELOGI(
        "iOS touch camera probe: stick ({}, {}) -> ({}, {}), {} floats "
        "changed",
        probe->last_stick_rx, probe->last_stick_ry, stick_rx, stick_ry,
        changed);
  }
  probe->last_stick_rx = stick_rx;
  probe->last_stick_ry = stick_ry;
}

void LogCameraHookResolution(uint32_t title_id, uint64_t module_hash,
                             const IOSTouchCameraAddresses& camera) {
  if (!camera.valid || !camera.build) {
    XELOGI(
        "iOS touch camera: title {:08X}, module {:016X}: no direct camera "
        "hook; swipe look stays",
        title_id, module_hash);
    return;
  }
  XELOGI(
      "iOS touch camera: title {:08X}, module {:016X}: {} "
      "(cg_fov {:08X}, base {:08X}, fovscale {:08X}, viewangles {:08X}, "
      "shift {:X})",
      title_id, module_hash, camera.build->name, camera.cg_fov_address,
      camera.base_pointer_address, camera.fovscale_address,
      camera.viewangles_address, camera.shift);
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
    runtime_model_->ConsumeCameraLookDegrees();
    runtime_model_->SetDirectCameraActive(false);
    camera_direct_active_ = false;
    camera_direct_yaw_ = 0.0f;
    camera_direct_pitch_ = 0.0f;
    return X_ERROR_SUCCESS;
  }
  out_state->gamepad.buttons = state.buttons;
  out_state->gamepad.left_trigger = state.left_trigger;
  out_state->gamepad.right_trigger = state.right_trigger;
  out_state->gamepad.thumb_lx = state.thumb_lx;
  out_state->gamepad.thumb_ly = state.thumb_ly;
  out_state->gamepad.thumb_rx = state.thumb_rx;
  out_state->gamepad.thumb_ry = state.thumb_ry;

  // Direct camera: for a supported title, apply the finger travel accumulated
  // since the last poll straight to the game's camera. This is what gives
  // native touch aim: the camera moves by the same angle per finger point,
  // with no stick deadzone, response curve or release tail.
  const IOSTouchPoint camera_degrees =
      runtime_model_->ConsumeCameraLookDegrees();
  auto* ks = kernel::kernel_state();
  if (ks) {
    auto module = ks->GetExecutableModule();
    const void* module_pointer = module.get();
    if (!camera_hook_resolved_ || camera_hook_module_ != module_pointer) {
      camera_hook_resolved_ = true;
      camera_hook_module_ = module_pointer;
      camera_hook_last_write_ = -1;
      camera_hook_logged_target_ = false;
      camera_direct_active_ = false;
      camera_direct_yaw_ = 0.0f;
      camera_direct_pitch_ = 0.0f;
      camera_probe_ = IOSTouchCameraProbe{};
      uint64_t module_hash = 0;
      camera_hook_addresses_ =
          ResolveCallOfDutyCameraHook(ks->memory(), ks, &module_hash);
      LogCameraHookResolution(ks->title_id(), module_hash,
                              camera_hook_addresses_);
    }
  } else {
    camera_hook_addresses_ = IOSTouchCameraAddresses{};
    camera_direct_active_ = false;
  }
  // The game only runs its camera update while the right stick has input,
  // so the swipe look stick stays on; the direct camera holds the game's
  // view angles as absolute touch angles so the game's own stick turn does
  // not accumulate on top of the finger travel.
  runtime_model_->SetDirectCameraActive(camera_hook_addresses_.valid);
  bool camera_applied = false;
  bool camera_target_ready = false;
  if (camera_hook_addresses_.valid && ks) {
    if (!camera_hook_logged_target_ &&
        (camera_degrees.x != 0.0f || camera_degrees.y != 0.0f)) {
      camera_hook_logged_target_ = true;
      LogCallOfDutyCameraTarget(ks->memory(), camera_hook_addresses_);
    }
    const bool touch_look_active =
        camera_degrees.x != 0.0f || camera_degrees.y != 0.0f ||
        state.swipe_look_stick || state.thumb_rx != 0 || state.thumb_ry != 0;
    camera_applied = DriveCallOfDutyCamera(
        ks->memory(), camera_hook_addresses_, camera_degrees, touch_look_active,
        &camera_direct_active_, &camera_direct_yaw_, &camera_direct_pitch_,
        &camera_target_ready);
    if (camera_degrees.x != 0.0f || camera_degrees.y != 0.0f) {
      const int write_state = camera_applied ? 1 : 0;
      if (camera_hook_last_write_ != write_state) {
        camera_hook_last_write_ = write_state;
        XELOGI(
            "iOS touch camera: {} touch camera delta ({}, {}), view ({}, {}), "
            "target {}",
            camera_applied ? "wrote" : "could not write", camera_degrees.x,
            camera_degrees.y, camera_direct_yaw_, camera_direct_pitch_,
            camera_target_ready ? "ready" : "missing");
      }
    }
    // The probe runs on the swipe look stick: while it is pushed, the probe
    // logs the floats that change in the image camera block, to confirm the
    // direct camera's angle writes stick.
    ProbeCallOfDutyCamera(ks->memory(), ks, camera_hook_addresses_,
                          &camera_probe_, state.thumb_rx, state.thumb_ry);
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
