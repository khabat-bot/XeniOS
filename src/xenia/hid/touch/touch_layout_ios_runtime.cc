/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/hid/touch/touch_layout_ios.h"

#include <cmath>
#include <memory>
#include <utility>

#include "xenia/hid/touch/touch_input_resolver.h"

namespace xe {
namespace hid {
namespace touch {

namespace {

// Ceiling on undelivered swipe-look travel (stick-seconds). This only stops
// a stalled poll from snapping the camera. It must stay at or above the
// resolver's own cap (0.25 s): a lower cap clipped fast swipes, so a quick
// move turned for a few frames and stopped. The overlay clears the queue
// when the look finger lifts, so the unspent travel does not tail out.
constexpr float kMaxLookTravelSeconds = 0.25f;
// Ceiling on undelivered direct-camera rotation, so a stalled poll cannot spin
// the camera on the next frame.
constexpr float kMaxCameraLookDegrees = 180.0f;

}  // namespace

void IOSTouchResolvedStateBuffer::Store(const IOSTouchResolvedState& state) {
  std::lock_guard<std::mutex> lock(mutex_);
  state_ = state;
}

IOSTouchResolvedState IOSTouchResolvedStateBuffer::Load() const {
  std::lock_guard<std::mutex> lock(mutex_);
  return state_;
}

IOSTouchRuntimeModel::IOSTouchRuntimeModel()
    : layout_(CreateDefaultIOSFPSLayoutModel()) {
  PublishControlsSnapshot();
}

void IOSTouchRuntimeModel::SetLayout(IOSTouchLayoutModel layout) {
  layout_ = std::move(layout);
  PublishControlsSnapshot();
}

void IOSTouchRuntimeModel::PublishControlsSnapshot() {
  auto snapshot =
      std::make_shared<const std::vector<IOSTouchControlDefinition>>(
          layout_.controls);
  std::lock_guard<std::mutex> lock(controls_snapshot_mutex_);
  controls_snapshot_ = std::move(snapshot);
}

std::shared_ptr<const std::vector<IOSTouchControlDefinition>>
IOSTouchRuntimeModel::LoadControlsSnapshot() const {
  std::lock_guard<std::mutex> lock(controls_snapshot_mutex_);
  return controls_snapshot_;
}

void IOSTouchRuntimeModel::StoreResolvedState(
    const IOSTouchResolvedState& state) {
  resolved_state_.Store(state);
}

IOSTouchResolvedState IOSTouchRuntimeModel::LoadResolvedState() const {
  return resolved_state_.Load();
}

void IOSTouchRuntimeModel::ResetResolvedState() {
  resolved_state_.Store(IOSTouchResolvedState{});
}

void IOSTouchRuntimeModel::AddLookTravel(const IOSTouchPoint& travel) {
  std::lock_guard<std::mutex> lock(look_travel_mutex_);
  look_travel_.x += travel.x;
  look_travel_.y += travel.y;
  const float magnitude = std::hypot(look_travel_.x, look_travel_.y);
  if (magnitude > kMaxLookTravelSeconds && magnitude > 0.0f) {
    const float scale = kMaxLookTravelSeconds / magnitude;
    look_travel_.x *= scale;
    look_travel_.y *= scale;
  }
}

IOSTouchPoint IOSTouchRuntimeModel::ConsumeLookTravel(float dt_seconds) {
  std::lock_guard<std::mutex> lock(look_travel_mutex_);
  return ConsumeTouchLookTravel(&look_travel_, dt_seconds);
}

void IOSTouchRuntimeModel::ResetLookTravel() {
  std::lock_guard<std::mutex> lock(look_travel_mutex_);
  look_travel_ = IOSTouchPoint{};
}

void IOSTouchRuntimeModel::AddCameraLookDegrees(
    const IOSTouchPoint& degrees) {
  std::lock_guard<std::mutex> lock(camera_look_mutex_);
  camera_look_degrees_.x += degrees.x;
  camera_look_degrees_.y += degrees.y;
  const float magnitude =
      std::hypot(camera_look_degrees_.x, camera_look_degrees_.y);
  if (magnitude > kMaxCameraLookDegrees && magnitude > 0.0f) {
    const float scale = kMaxCameraLookDegrees / magnitude;
    camera_look_degrees_.x *= scale;
    camera_look_degrees_.y *= scale;
  }
}

IOSTouchPoint IOSTouchRuntimeModel::ConsumeCameraLookDegrees() {
  std::lock_guard<std::mutex> lock(camera_look_mutex_);
  const IOSTouchPoint degrees = camera_look_degrees_;
  camera_look_degrees_ = IOSTouchPoint{};
  return degrees;
}

void IOSTouchRuntimeModel::SetDirectCameraActive(bool active) {
  direct_camera_active_.store(active, std::memory_order_relaxed);
}

bool IOSTouchRuntimeModel::DirectCameraActive() const {
  return direct_camera_active_.load(std::memory_order_relaxed);
}

}  // namespace touch
}  // namespace hid
}  // namespace xe
