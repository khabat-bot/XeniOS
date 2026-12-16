/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#ifndef XENIA_HID_TOUCH_TOUCH_INPUT_RESOLVER_H_
#define XENIA_HID_TOUCH_TOUCH_INPUT_RESOLVER_H_

#include <cstdint>

#include "xenia/hid/touch/touch_layout_ios.h"

namespace xe::hid::touch {

enum class IOSTouchComboSubzone : uint8_t {
  kNone = 0,
  kStick,
  kDpadUp,
  kDpadDown,
  kDpadLeft,
  kDpadRight,
};

struct IOSTouchInputCapture {
  IOSTouchPoint anchor_point;
  IOSTouchPoint current_point;
  double began_time = 0.0;
  bool secondary_behavior_triggered = false;
  IOSTouchComboSubzone combo_subzone = IOSTouchComboSubzone::kNone;
};

struct IOSTouchInteractionBehaviorState {
  bool active = false;
  IOSTouchAnalogOutput analog_output = IOSTouchAnalogOutput::kNone;
  IOSTouchAnalogTuning analog_tuning;
  bool enables_relative_look = false;
  float relative_look_scale = 1.0f;
};

// Estimates finger velocity from hardware timestamps, not UIKit delivery
// cadence. The owner keeps one estimator per active touch capture.
class IOSTouchSwipeLook {
 public:
  void AddSample(IOSTouchPoint delta, double sample_time, double elapsed_seconds,
                 float smoothing);
  IOSTouchPoint StickAt(double now, const IOSTouchAnalogTuning& tuning,
                        float points_per_full_scale, float vertical_scale,
                        float look_strength, float held_look_scale) const;

 private:
  IOSTouchPoint velocity_{};
  double last_sample_time_ = 0.0;
  double last_motion_time_ = 0.0;
};

IOSTouchPoint ClampTouchLookVector(IOSTouchPoint value);
IOSTouchPoint ApplyTouchAnalogTuning(IOSTouchPoint value,
                                     const IOSTouchAnalogTuning& tuning);
IOSTouchPoint ApplyTouchAnalogTuningWithVelocity(
    IOSTouchPoint value, const IOSTouchAnalogTuning& tuning,
    float velocity_full_scales_per_second);
IOSTouchPoint TouchSwipeLookVectorForDelta(IOSTouchPoint delta,
                                           float look_scale,
                                           float points_per_full_scale,
                                           float vertical_scale);
// Converts raw finger travel into the camera rotation for a direct camera
// hook. Unlike the swipe-stick path, this has no deadzone, response curve,
// acceleration or release tail: a point of finger travel always turns the
// camera by the same angle. |look_scale| is the Look Strength multiplier
// (1.0 at the default setting) and |vertical_scale| is the global vertical
// multiplier. The per-control tuning supplies horizontal/vertical scales
// and the invert flags.
IOSTouchPoint TouchDirectCameraDegreesForDelta(
    IOSTouchPoint delta, float look_scale, float points_per_full_scale,
    float vertical_scale, const IOSTouchAnalogTuning& tuning);
// Converts accumulated swipe-look travel (in stick-seconds) into the right
// thumb output for one emulated frame. `travel` is consumed in place. Output
// stays zero while the accumulated travel is too small to clear the thumb
// deadzone most games apply, so fine aim is delayed instead of discarded.
IOSTouchPoint ConsumeTouchLookTravel(IOSTouchPoint* travel, float dt_seconds);
IOSTouchComboSubzone ResolveTouchComboSubzone(
    const IOSTouchControlDefinition& control,
    const IOSTouchRect& resolved_frame, IOSTouchPoint point);
bool TouchControlContainsPoint(const IOSTouchControlDefinition& control,
                               const IOSTouchRect& resolved_frame,
                               IOSTouchPoint point);
int16_t TouchAxisFromUnit(float unit_value);
bool TouchStatesEqualIgnoringPacket(const IOSTouchResolvedState& left,
                                    const IOSTouchResolvedState& right);
void ApplyTouchActionMapping(const IOSTouchControlDefinition& control,
                             IOSTouchResolvedState* state);
void ApplyTouchActionMappingForAction(IOSTouchAction action,
                                      IOSTouchResolvedState* state);
bool TouchInteractionBehaviorConfigured(
    const IOSTouchInteractionBehavior& behavior);
IOSTouchInteractionBehaviorState ResolveTouchInteractionBehaviorState(
    const IOSTouchInteractionBehavior& behavior,
    const IOSTouchInputCapture& capture, double current_time);
bool TouchControlUsesDeferredPrimaryTap(
    const IOSTouchControlDefinition& control);
IOSTouchPoint MoveStickUnitVectorForCapture(
    const IOSTouchControlDefinition& control, const IOSTouchRect& frame,
    const IOSTouchInputCapture& capture);
bool MoveStickCaptureQualifiesForDoubleTapForward(
    const IOSTouchControlDefinition& control, const IOSTouchRect& frame,
    const IOSTouchInputCapture& capture, double current_time);

}  // namespace xe::hid::touch

#endif  // XENIA_HID_TOUCH_TOUCH_INPUT_RESOLVER_H_
