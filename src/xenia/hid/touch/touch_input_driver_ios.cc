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
#include <string>
#include <utility>

#include "third_party/fmt/include/fmt/format.h"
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
  // The camera and fovscale globals must still be mapped after following the
  // cg_fov name; a different title update can move them out of the image.
  if (!memory->LookupHeap(resolved.base_pointer_address) ||
      !memory->LookupHeap(resolved.fovscale_address)) {
    return IOSTouchCameraAddresses{};
  }
  return resolved;
}

// Logs the camera pointer, fovscale and angles a first camera write will use,
// so a wrong table or a moved camera structure shows up in the log.
void LogCallOfDutyCameraTarget(Memory* memory,
                               const IOSTouchCameraAddresses& camera) {
  if (!memory) {
    return;
  }
  const auto* base_pointer =
      memory->TranslateVirtual<xe::be<uint32_t>*>(camera.base_pointer_address);
  const uint32_t base_address =
      base_pointer ? static_cast<uint32_t>(*base_pointer) : 0;
  const auto* fovscale_pointer =
      memory->TranslateVirtual<xe::be<float>*>(camera.fovscale_address);
  const float fovscale =
      fovscale_pointer ? static_cast<float>(*fovscale_pointer) : 0.0f;
  const uint32_t yaw_address =
      base_address + static_cast<uint32_t>(camera.yaw_offset);
  const xe::be<float>* yaw = nullptr;
  const xe::be<float>* pitch = nullptr;
  if (base_address && memory->LookupHeap(yaw_address) &&
      memory->LookupHeap(yaw_address - 4u)) {
    yaw = memory->TranslateVirtual<xe::be<float>*>(yaw_address);
    pitch = memory->TranslateVirtual<xe::be<float>*>(yaw_address - 4u);
  }
  XELOGI(
      "iOS touch camera: pointer {:08X}, base {:08X}, fovscale {}, yaw {}, "
      "pitch {}",
      camera.base_pointer_address, base_address, fovscale,
      yaw ? static_cast<float>(*yaw) : 0.0f,
      pitch ? static_cast<float>(*pitch) : 0.0f);
}

// Writes the touch rotation straight into the game's camera yaw and pitch,
// the way Xenia Canary Mousehook does for Call of Duty. Returns false when
// the game is in a menu (the camera base pointer is null), so the pending
// rotation is dropped instead of being applied later. |out_target_ready| is
// true whenever the camera angles can be written right now, even with no
// pending rotation.
bool ApplyCallOfDutyCameraDelta(Memory* memory,
                                const IOSTouchCameraAddresses& camera,
                                const IOSTouchPoint& degrees,
                                bool* out_target_ready) {
  if (out_target_ready) {
    *out_target_ready = false;
  }
  if (!memory) {
    return false;
  }
  const auto* base_pointer =
      memory->TranslateVirtual<xe::be<uint32_t>*>(camera.base_pointer_address);
  if (!base_pointer) {
    return false;
  }
  const uint32_t base_address = static_cast<uint32_t>(*base_pointer);
  if (base_address == 0) {
    return false;
  }
  const auto* fovscale_pointer =
      memory->TranslateVirtual<xe::be<float>*>(camera.fovscale_address);
  if (!fovscale_pointer) {
    return false;
  }
  const uint32_t yaw_address =
      base_address + static_cast<uint32_t>(camera.yaw_offset);
  const uint32_t pitch_address = yaw_address - 4u;
  if (!memory->LookupHeap(yaw_address) || !memory->LookupHeap(pitch_address)) {
    return false;
  }
  auto* yaw = memory->TranslateVirtual<xe::be<float>*>(yaw_address);
  auto* pitch = memory->TranslateVirtual<xe::be<float>*>(pitch_address);
  if (!yaw || !pitch) {
    return false;
  }
  if (out_target_ready) {
    *out_target_ready = true;
  }
  if (degrees.x == 0.0f && degrees.y == 0.0f) {
    return false;
  }
  const float fovscale = static_cast<float>(*fovscale_pointer);
  const IOSTouchPoint scaled = ScaleIOSTouchCameraForFov(degrees, fovscale);
  const float yaw_value = static_cast<float>(*yaw);
  const float pitch_value = static_cast<float>(*pitch);
  if (!std::isfinite(yaw_value) || !std::isfinite(pitch_value)) {
    return false;
  }
  // A rightward finger swipe turns right (yaw decreases in the camera's
  // coordinate system); a downward swipe looks down.
  *yaw = yaw_value - scaled.x;
  *pitch = pitch_value + scaled.y;
  return true;
}

// --- Temporary camera probe ----------------------------------------------
//
// The direct camera writes the camera angles at the offset Mousehook uses.
// When that does not turn the game's camera, the game keeps its live angles
// somewhere else, or overwrites this copy. The probe finds the live angles:
// on a poll where the swipe look stick is pushed it snapshots the camera
// structure and the game's writable data pages, and on the next poll logs the
// floats the game changed while turning its camera. It also logs whether the
// angles the direct camera writes are still there on the following poll.

constexpr uint32_t kCameraProbeHeapRange = 0x200000;
constexpr uint32_t kCameraProbeMinStick = 10000;

bool CameraProbeReadable(Memory* memory, uint32_t address, uint32_t size) {
  if (!memory || !size || address + size < address) {
    return false;
  }
  const auto access = memory->QueryRangeAccess(address, size);
  return access == xe::memory::PageAccess::kReadWrite ||
         access == xe::memory::PageAccess::kReadOnly;
}

// Reads the camera yaw and pitch the direct hook writes. Returns false when
// the camera pointer or the angle storage is not there (a menu).
bool ReadCallOfDutyCameraAngles(Memory* memory,
                                const IOSTouchCameraAddresses& camera,
                                float* out_yaw, float* out_pitch) {
  if (!memory || !camera.valid) {
    return false;
  }
  const auto* base_pointer =
      memory->TranslateVirtual<xe::be<uint32_t>*>(camera.base_pointer_address);
  if (!base_pointer) {
    return false;
  }
  const uint32_t base_address = static_cast<uint32_t>(*base_pointer);
  if (!base_address) {
    return false;
  }
  const uint32_t yaw_address =
      base_address + static_cast<uint32_t>(camera.yaw_offset);
  const uint32_t pitch_address = yaw_address - 4u;
  if (!memory->LookupHeap(yaw_address) || !memory->LookupHeap(pitch_address)) {
    return false;
  }
  const auto* yaw = memory->TranslateVirtual<xe::be<float>*>(yaw_address);
  const auto* pitch = memory->TranslateVirtual<xe::be<float>*>(pitch_address);
  if (!yaw || !pitch) {
    return false;
  }
  if (out_yaw) {
    *out_yaw = static_cast<float>(*yaw);
  }
  if (out_pitch) {
    *out_pitch = static_cast<float>(*pitch);
  }
  return true;
}

void AddCameraProbePages(Memory* memory, IOSTouchCameraProbe* probe,
                         uint32_t start, uint32_t size, uint32_t page_size) {
  if (!memory || !probe || !page_size || !size) {
    return;
  }
  const uint32_t end = start + size;
  if (end < start) {
    return;
  }
  const uint32_t page_mask = page_size - 1;
  for (uint32_t address = start & ~page_mask; address < end;) {
    if (CameraProbeReadable(memory, address, page_size)) {
      IOSTouchCameraProbe::Page page;
      page.address = address;
      page.bytes.resize(page_size);
      std::memcpy(page.bytes.data(),
                  memory->TranslateVirtual<const uint8_t*>(address),
                  page_size);
      probe->pages.push_back(std::move(page));
    }
    if (address > 0xFFFFFFFFu - page_size) {
      break;
    }
    address += page_size;
  }
}

void ProbeCallOfDutyCamera(Memory* memory, kernel::KernelState* ks,
                           const IOSTouchCameraAddresses& camera,
                           IOSTouchCameraProbe* probe, int16_t stick_rx,
                           int16_t stick_ry) {
  if (!memory || !ks || !camera.valid || !probe) {
    return;
  }
  if (!probe->has_snapshot) {
    if (probe->scans >= 2 ||
        (std::abs(int32_t(stick_rx)) < kCameraProbeMinStick &&
         std::abs(int32_t(stick_ry)) < kCameraProbeMinStick)) {
      return;
    }
    probe->pages.clear();
    probe->base = 0;
    probe->image_base = 0;
    probe->stick_rx = stick_rx;
    probe->stick_ry = stick_ry;
    const auto* base_pointer = memory->TranslateVirtual<xe::be<uint32_t>*>(
        camera.base_pointer_address);
    if (base_pointer) {
      probe->base = static_cast<uint32_t>(*base_pointer);
    }
    if (probe->base > kCameraProbeHeapRange) {
      const auto* heap = memory->LookupHeap(probe->base);
      AddCameraProbePages(memory, probe,
                          probe->base - kCameraProbeHeapRange,
                          kCameraProbeHeapRange * 2,
                          heap ? heap->page_size() : 0x10000u);
    }
    if (auto module = ks->GetExecutableModule()) {
      if (auto* xex = module->xex_module()) {
        const uint32_t image_base = xex->base_address();
        const uint32_t image_size = image_base ? xex->image_size() : 0;
        probe->image_base = image_base;
        const auto* image_heap = memory->LookupHeap(image_base);
        const uint32_t page_size =
            image_heap ? image_heap->page_size() : 0x10000u;
        if (image_base && image_size && page_size) {
          for (uint32_t address = probe->image_base;
               address - probe->image_base < image_size;) {
            xex2_section_type section_type = XEX_SECTION_CODE;
            if (xex->GetPageSectionType(address, &section_type) &&
                section_type == XEX_SECTION_DATA &&
                CameraProbeReadable(memory, address, page_size)) {
              IOSTouchCameraProbe::Page page;
              page.address = address;
              page.bytes.resize(page_size);
              std::memcpy(page.bytes.data(),
                          memory->TranslateVirtual<const uint8_t*>(address),
                          page_size);
              probe->pages.push_back(std::move(page));
            }
            if (address > 0xFFFFFFFFu - page_size) {
              break;
            }
            address += page_size;
          }
        }
      }
    }
    probe->has_snapshot = true;
    XELOGI(
        "iOS touch camera probe: snapshot stick ({}, {}), base {:08X}, image "
        "base {:08X}, {} pages",
        stick_rx, stick_ry, probe->base, probe->image_base,
        probe->pages.size());
    return;
  }

  // Compare the snapshot with memory now: the game has run a frame with the
  // stick from the snapshot poll.
  struct Change {
    uint32_t address;
    float change;
    float old_value;
    float new_value;
  };
  std::vector<Change> changes;
  for (const auto& page : probe->pages) {
    const auto* current =
        memory->TranslateVirtual<const uint8_t*>(page.address);
    if (!current) {
      continue;
    }
    for (size_t offset = 0; offset + 4 <= page.bytes.size(); offset += 4) {
      float old_value, new_value;
      std::memcpy(&old_value, page.bytes.data() + offset, 4);
      std::memcpy(&new_value, current + offset, 4);
      old_value = xe::byte_swap(old_value);
      new_value = xe::byte_swap(new_value);
      if (!std::isfinite(old_value) || !std::isfinite(new_value)) {
        continue;
      }
      if (std::fabs(old_value) > 1000.0f || std::fabs(new_value) > 1000.0f) {
        continue;
      }
      const float change = std::fabs(new_value - old_value);
      if (change < 0.0005f || change > 90.0f) {
        continue;
      }
      changes.push_back(Change{page.address + uint32_t(offset), change,
                               old_value, new_value});
    }
  }
  std::sort(changes.begin(), changes.end(),
            [](const Change& a, const Change& b) {
              return a.change > b.change;
            });
  XELOGI("iOS touch camera probe: compare stick ({}, {}): {} floats changed",
         probe->stick_rx, probe->stick_ry, changes.size());
  if (changes.empty() && probe->compares < 3) {
    // The game did not run a frame with the stick yet: keep the snapshot
    // and look again on the next poll.
    probe->compares++;
    return;
  }
  const size_t log_count = std::min<size_t>(changes.size(), 64);
  for (size_t i = 0; i < log_count; ++i) {
    const Change& change = changes[i];
    std::string label;
    if (probe->base && change.address >= probe->base &&
        change.address - probe->base < 0x1000000u) {
      label = fmt::format("base+{:X}", change.address - probe->base);
    } else if (probe->base && change.address < probe->base &&
               probe->base - change.address < 0x1000000u) {
      label = fmt::format("base-{:X}", probe->base - change.address);
    } else if (probe->image_base && change.address >= probe->image_base) {
      label = fmt::format("image+{:X}", change.address - probe->image_base);
    } else {
      label = fmt::format("{:08X}", change.address);
    }
    XELOGI("iOS touch camera probe: change {} ({}) {} -> {}", label,
           change.change, change.old_value, change.new_value);
  }
  probe->pages.clear();
  probe->pages.shrink_to_fit();
  probe->has_snapshot = false;
  probe->compares = 0;
  probe->scans++;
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
      "(cg_fov {:08X}, base {:08X}, fovscale {:08X}, shift {:X})",
      title_id, module_hash, camera.build->name, camera.cg_fov_address,
      camera.base_pointer_address, camera.fovscale_address, camera.shift);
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
      camera_probe_ = IOSTouchCameraProbe{};
      uint64_t module_hash = 0;
      camera_hook_addresses_ =
          ResolveCallOfDutyCameraHook(ks->memory(), ks, &module_hash);
      LogCameraHookResolution(ks->title_id(), module_hash,
                              camera_hook_addresses_);
    }
  } else {
    camera_hook_addresses_ = IOSTouchCameraAddresses{};
  }
  runtime_model_->SetDirectCameraActive(camera_hook_addresses_.valid);
  bool camera_applied = false;
  bool camera_target_ready = false;
  if (camera_hook_addresses_.valid && ks) {
    if (!camera_hook_logged_target_ &&
        (camera_degrees.x != 0.0f || camera_degrees.y != 0.0f)) {
      camera_hook_logged_target_ = true;
      LogCallOfDutyCameraTarget(ks->memory(), camera_hook_addresses_);
    }
    float camera_before_yaw = 0.0f;
    float camera_before_pitch = 0.0f;
    const bool camera_before_read =
        (camera_degrees.x != 0.0f || camera_degrees.y != 0.0f) &&
        ReadCallOfDutyCameraAngles(ks->memory(), camera_hook_addresses_,
                                   &camera_before_yaw, &camera_before_pitch);
    camera_applied = ApplyCallOfDutyCameraDelta(
        ks->memory(), camera_hook_addresses_, camera_degrees,
        &camera_target_ready);
    if (camera_degrees.x != 0.0f || camera_degrees.y != 0.0f) {
      const int write_state = camera_applied ? 1 : 0;
      if (camera_hook_last_write_ != write_state) {
        camera_hook_last_write_ = write_state;
        XELOGI("iOS touch camera: {} touch camera delta ({}, {}), target {}",
               camera_applied ? "wrote" : "could not write", camera_degrees.x,
               camera_degrees.y, camera_target_ready ? "ready" : "missing");
      }
      if (camera_applied && camera_probe_.writes_logged < 24) {
        float after_yaw = 0.0f;
        float after_pitch = 0.0f;
        const bool after_read = ReadCallOfDutyCameraAngles(
            ks->memory(), camera_hook_addresses_, &after_yaw, &after_pitch);
        XELOGI(
            "iOS touch camera probe: write stick ({}, {}), angles ({}, {}) -> "
            "({}, {})",
            state.thumb_rx, state.thumb_ry,
            camera_before_read ? camera_before_yaw : 0.0f,
            camera_before_read ? camera_before_pitch : 0.0f,
            after_read ? after_yaw : 0.0f,
            after_read ? after_pitch : 0.0f);
        camera_probe_.writes_logged++;
        camera_probe_.pending_readback = true;
      }
    } else if (camera_probe_.pending_readback &&
               camera_probe_.readbacks_logged < 24) {
      float yaw = 0.0f;
      float pitch = 0.0f;
      if (ReadCallOfDutyCameraAngles(ks->memory(), camera_hook_addresses_,
                                     &yaw, &pitch)) {
        XELOGI("iOS touch camera probe: readback angles ({}, {})", yaw, pitch);
        camera_probe_.readbacks_logged++;
      }
    }
    // The swipe look stick is passed on while the direct camera is probed, so
    // the game turns its own camera with it and the probe can see where the
    // live angles change. The direct camera writes stay on as well, so the
    // readback still shows whether the game overwrites the angles it writes.
    if (camera_probe_.stick_logs < 12 && camera_target_ready &&
        (std::abs(int32_t(state.thumb_rx)) >= kCameraProbeMinStick ||
         std::abs(int32_t(state.thumb_ry)) >= kCameraProbeMinStick)) {
      float yaw = 0.0f;
      float pitch = 0.0f;
      if (ReadCallOfDutyCameraAngles(ks->memory(), camera_hook_addresses_,
                                     &yaw, &pitch)) {
        XELOGI(
            "iOS touch camera probe: stick ({}, {}), assumed angles ({}, {})",
            state.thumb_rx, state.thumb_ry, yaw, pitch);
        camera_probe_.stick_logs++;
      }
    }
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
