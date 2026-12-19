/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/hid/touch/touch_input_resolver.h"

#include <algorithm>
#include <cmath>
#include <limits>

#include "xenia/hid/input.h"

namespace xe::hid::touch {
namespace {

constexpr float kTouchAxisMax = 32767.0f;
constexpr float kTouchComboStickRadiusFraction = 0.36f;
constexpr float kMoveStickDoubleTapMaxSeconds = 0.34f;
constexpr float kMoveStickDoubleTapForwardThreshold = 0.58f;
constexpr float kMoveStickDoubleTapLateralThreshold = 0.58f;

// Hold through one 30 Hz delivery interval so even a slowed UI does not
// pulse the stick. Fade quickly if UIKit stops reporting motion.
constexpr double kSwipeLookHoldSeconds = 0.034;
constexpr double kSwipeLookTimeoutSeconds = 0.046;
constexpr double kSwipeLookSmoothingSeconds = 0.010;
constexpr float kSwipeLookReferenceSeconds = 1.0f / 60.0f;
// Degrees of camera turn per full-stick 1/60 s of travel. CoD at full right
// stick turns roughly 180 degrees per second, so 3 degrees per 12 points at
// the default Swipe Distance; Look Strength and Swipe Distance still scale it.
constexpr float kDirectCameraDegreesPerFullScale = 3.0f;

IOSTouchPoint ScaleTouchAnalogDirection(IOSTouchPoint value,
                                        const IOSTouchAnalogTuning& tuning) {
  value.x *= std::clamp(tuning.horizontal_scale, 0.1f, 4.0f);
  value.y *= std::clamp(tuning.vertical_scale, 0.1f, 4.0f);
  if (tuning.invert_x) {
    value.x = -value.x;
  }
  if (tuning.invert_y) {
    value.y = -value.y;
  }

  const float abs_x = std::abs(value.x);
  const float abs_y = std::abs(value.y);
  const float dominant_axis = std::max(abs_x, abs_y);
  if (dominant_axis > 0.0f) {
    const float diagonal_mix = std::min(abs_x, abs_y) / dominant_axis;
    const float diagonal_target = std::clamp(tuning.diagonal_scale, 0.1f, 4.0f);
    const float diagonal_scale = 1.0f + (diagonal_target - 1.0f) * diagonal_mix;
    value.x *= diagonal_scale;
    value.y *= diagonal_scale;
  }
  return value;
}

IOSTouchPoint ApplyTouchAnalogTuningImpl(
    IOSTouchPoint value, const IOSTouchAnalogTuning& tuning,
    bool apply_deadzone, float velocity_full_scales_per_second) {
  if (tuning.invert_x) {
    value.x = -value.x;
  }
  if (tuning.invert_y) {
    value.y = -value.y;
  }

  const float magnitude = std::hypot(value.x, value.y);
  if (apply_deadzone) {
    const float deadzone = std::clamp(tuning.deadzone, 0.0f, 0.95f);
    if (magnitude <= deadzone || magnitude <= 0.0f) {
      return IOSTouchPoint{};
    }
    const float rescaled_magnitude = std::clamp(
        (magnitude - deadzone) / std::max(1.0f - deadzone, 0.001f), 0.0f, 1.0f);
    value.x = value.x / magnitude * rescaled_magnitude;
    value.y = value.y / magnitude * rescaled_magnitude;
  }

  value.x *= std::clamp(tuning.horizontal_scale, 0.1f, 4.0f);
  value.y *= std::clamp(tuning.vertical_scale, 0.1f, 4.0f);

  const float abs_x = std::abs(value.x);
  const float abs_y = std::abs(value.y);
  const float dominant_axis = std::max(abs_x, abs_y);
  if (dominant_axis > 0.0f) {
    const float diagonal_mix = std::min(abs_x, abs_y) / dominant_axis;
    const float diagonal_target = std::clamp(tuning.diagonal_scale, 0.1f, 4.0f);
    const float diagonal_scale = 1.0f + (diagonal_target - 1.0f) * diagonal_mix;
    value.x *= diagonal_scale;
    value.y *= diagonal_scale;
  }

  const float tuned_magnitude = std::hypot(value.x, value.y);
  if (tuned_magnitude > 0.0f) {
    const float curve = std::clamp(tuning.response_curve, 0.25f, 4.0f);
    const float curved_magnitude =
        std::pow(std::min(tuned_magnitude, 1.0f), curve);
    const float curve_scale = curved_magnitude / tuned_magnitude;
    value.x *= curve_scale;
    value.y *= curve_scale;
  }

  const float acceleration = std::clamp(tuning.acceleration_scale, 0.0f, 2.0f);
  if (acceleration > 0.0f && velocity_full_scales_per_second > 0.0f) {
    const float velocity_mix =
        std::clamp(velocity_full_scales_per_second / 80.0f, 0.0f, 1.0f);
    const float acceleration_boost = 1.0f + acceleration * velocity_mix;
    value.x *= acceleration_boost;
    value.y *= acceleration_boost;
  }

  const float max_output = std::clamp(tuning.max_output, 0.1f, 1.0f);
  const float output_magnitude = std::hypot(value.x, value.y);
  if (output_magnitude > max_output && output_magnitude > 0.0f) {
    const float scale = max_output / output_magnitude;
    value.x *= scale;
    value.y *= scale;
  }

  return ClampTouchLookVector(value);
}

}  // namespace

IOSTouchPoint ClampTouchLookVector(IOSTouchPoint value) {
  return IOSTouchPoint{std::clamp(value.x, -1.0f, 1.0f),
                       std::clamp(value.y, -1.0f, 1.0f)};
}

IOSTouchPoint ApplyTouchAnalogTuning(IOSTouchPoint value,
                                     const IOSTouchAnalogTuning& tuning) {
  return ApplyTouchAnalogTuningImpl(value, tuning, true, 0.0f);
}

IOSTouchPoint ApplyTouchAnalogTuningWithVelocity(
    IOSTouchPoint value, const IOSTouchAnalogTuning& tuning,
    float velocity_full_scales_per_second) {
  return ApplyTouchAnalogTuningImpl(
      value, tuning, true, std::max(0.0f, velocity_full_scales_per_second));
}

IOSTouchPoint TouchSwipeLookVectorForDelta(IOSTouchPoint delta,
                                           float look_scale,
                                           float points_per_full_scale,
                                           float vertical_scale) {
  const float safe_points_per_full_scale =
      std::clamp(points_per_full_scale, 1.0f, 64.0f);
  const float clamped_look_scale = std::clamp(look_scale, 0.25f, 4.0f);
  const float clamped_vertical_scale = std::clamp(vertical_scale, 0.25f, 4.0f);
  return ClampTouchLookVector(
      IOSTouchPoint{delta.x / safe_points_per_full_scale * clamped_look_scale,
                    -delta.y / safe_points_per_full_scale * clamped_look_scale *
                        clamped_vertical_scale});
}

namespace {
// The mean of a deflection that fades from full to none over `hold_seconds`,
// across `sample_seconds` until the next sample replaces it.
float MeanLookHold(float sample_seconds, float hold_seconds) {
  if (sample_seconds <= hold_seconds) {
    return 1.0f - sample_seconds / (2.0f * hold_seconds);
  }
  return hold_seconds / (2.0f * sample_seconds);
}
}  // namespace

float TouchLookSampleScale(float sample_seconds, float hold_seconds) {
  // A finger still for longer than this moved in one sample of its own.
  const float sample = std::clamp(sample_seconds, 1.0f / 240.0f, 1.0f / 30.0f);
  const float hold = std::max(hold_seconds, 1.0f / 240.0f);
  const float reference = kTouchLookReferenceSampleSeconds;
  return reference * MeanLookHold(reference, hold) /
         (sample * MeanLookHold(sample, hold));
}

void IOSTouchSwipeLook::AddSample(IOSTouchPoint delta, double sample_time,
                                  double elapsed_seconds, float smoothing) {
  if (sample_time <= last_sample_time_ || !(elapsed_seconds > 0.0)) {
    return;
  }
  last_sample_time_ = sample_time;

  const IOSTouchPoint sample{static_cast<float>(delta.x / elapsed_seconds),
                             static_cast<float>(delta.y / elapsed_seconds)};
  const bool moved = delta.x != 0.0f || delta.y != 0.0f;
  const bool expired =
      sample_time - last_motion_time_ >= kSwipeLookTimeoutSeconds;
  if (moved) {
    last_motion_time_ = sample_time;
  }
  const float alignment = sample.x * velocity_.x + sample.y * velocity_.y;
  if (expired || (moved && alignment <= 0.0f)) {
    // Don't let old motion pull against a new swipe or a direction reversal.
    velocity_ = sample;
    return;
  }

  // Smooth velocity once, using time rather than per-event weights. A single
  // zero delta (common during fine motion at high sample rates) should slow
  // the stick without cutting it out or extending the inactivity deadline.
  const float retention = moved ? std::clamp(smoothing, 0.0f, 0.95f) : 0.0f;
  const double time_constant = kSwipeLookSmoothingSeconds -
                               std::log1p(-retention) * kSwipeLookReferenceSeconds;
  const float blend =
      static_cast<float>(-std::expm1(-elapsed_seconds / time_constant));
  velocity_.x += (sample.x - velocity_.x) * blend;
  velocity_.y += (sample.y - velocity_.y) * blend;
}

IOSTouchPoint IOSTouchSwipeLook::StickAt(
    double now, const IOSTouchAnalogTuning& tuning, float points_per_full_scale,
    float vertical_scale, float look_strength, float held_look_scale) const {
  const double age = now - last_motion_time_;
  if (last_motion_time_ <= 0.0 || age >= kSwipeLookTimeoutSeconds) {
    return {};
  }
  // Remove a small amount of thumb jitter before applying sensitivity. Subtract
  // it continuously so slow precision aim doesn't jump at the noise floor.
  constexpr float kNoisePointsPerSecond = 4.0f;
  const float speed = std::hypot(velocity_.x, velocity_.y);
  if (speed <= kNoisePointsPerSecond) {
    return {};
  }
  const float distance = std::clamp(points_per_full_scale, 1.0f, 64.0f);
  const float scale = (1.0f - kNoisePointsPerSecond / speed) *
                      kSwipeLookReferenceSeconds * look_strength / distance;
  const IOSTouchPoint rate = ScaleTouchAnalogDirection(
      {velocity_.x * scale,
       -velocity_.y * scale * std::clamp(vertical_scale, 0.25f, 4.0f)},
      tuning);
  const float magnitude = std::hypot(rate.x, rate.y);
  const float deadzone = std::clamp(tuning.deadzone, 0.0f, 0.95f);
  if (magnitude <= deadzone) {
    return {};
  }
  float output = std::pow((magnitude - deadzone) / (1.0f - deadzone),
                          std::clamp(tuning.response_curve, 0.25f, 4.0f));
  output *= 1.0f + std::clamp(tuning.acceleration_scale, 0.0f, 2.0f) *
                      std::min(speed / distance / 80.0f, 1.0f);
  const float fade = static_cast<float>(std::clamp(
      (kSwipeLookTimeoutSeconds - age) /
          (kSwipeLookTimeoutSeconds - kSwipeLookHoldSeconds),
      0.0, 1.0));
  // Cap the tuned rate, then apply ADS. Never clip the displacement of an
  // individual touch sample. No deadzone is added to the stick output.
  output = std::min(output, std::clamp(tuning.max_output, 0.1f, 1.0f));
  output = std::min(output * held_look_scale, 1.0f) * fade;
  if (output <= 0.0f) {
    return {};
  }
  return {rate.x / magnitude * output, rate.y / magnitude * output};
}

IOSTouchPoint TouchDirectCameraDegreesForDelta(
    IOSTouchPoint delta, float look_scale, float points_per_full_scale,
    float vertical_scale, const IOSTouchAnalogTuning& tuning) {
  const float safe_points_per_full_scale =
      std::clamp(points_per_full_scale, 1.0f, 64.0f);
  const float clamped_look_scale = std::clamp(look_scale, 0.05f, 8.0f);
  const float degrees_per_point =
      kDirectCameraDegreesPerFullScale * clamped_look_scale /
      safe_points_per_full_scale;
  float x = delta.x * degrees_per_point *
            std::clamp(tuning.horizontal_scale, 0.1f, 4.0f);
  float y = delta.y * degrees_per_point *
            std::clamp(tuning.vertical_scale, 0.1f, 4.0f) *
            std::clamp(vertical_scale, 0.25f, 4.0f);
  if (tuning.invert_x) {
    x = -x;
  }
  if (tuning.invert_y) {
    y = -y;
  }
  return {x, y};
}

IOSTouchPoint TouchSwipeLookTravelForDelta(
    IOSTouchPoint delta, float look_scale, float points_per_full_scale,
    float vertical_scale, const IOSTouchAnalogTuning& tuning) {
  const float safe_points_per_full_scale =
      std::clamp(points_per_full_scale, 1.0f, 64.0f);
  const float clamped_look_scale = std::clamp(look_scale, 0.05f, 8.0f);
  // Calibrated against the old velocity swipe path: with Swipe Distance
  // 3.5 pt and Look Strength at its maximum (2x), full stick starts near
  // 420 pt/s of finger speed, so slow drags turn slowly and fast drags turn
  // faster instead of jumping straight to a spin. The old path clipped at
  // full stick, so a fast flick lost travel; queuing it keeps the turn equal
  // to the finger distance.
  constexpr float kSwipeLookTravelReferenceSeconds = 1.0f / 240.0f;
  const float stick_seconds_per_point =
      clamped_look_scale * kSwipeLookTravelReferenceSeconds /
      safe_points_per_full_scale;
  const IOSTouchPoint direction = ScaleTouchAnalogDirection(
      {delta.x, -delta.y * std::clamp(vertical_scale, 0.25f, 4.0f)},
      tuning);
  return {direction.x * stick_seconds_per_point,
          direction.y * stick_seconds_per_point};
}

namespace {

// Most games, WaW included, ignore a right stick below the start of their own
// deadzone (about 0.2 to 0.3). Sending the raw travel rate made slow drags
// fall under that deadzone and turn nothing, then jump to a fast spin as
// soon as the finger moved faster. So while the finger moves at all, hold the
// stick at a base clearly past that deadzone (0.35) and let the travel rate
// (finger speed) raise it smoothly to full stick. Travel below kMin is kept
// for a later frame instead of dropped.
constexpr float kSwipeLookMinStick = 0.35f;
constexpr float kMinTouchLookEffectiveStick = 0.02f;
// Ceiling on undelivered travel, so a stalled poll cannot snap the camera.
constexpr float kMaxTouchLookTravelSeconds = 0.25f;

}  // namespace

IOSTouchPoint ConsumeTouchLookTravel(IOSTouchPoint* travel, float dt_seconds) {
  if (!travel) {
    return IOSTouchPoint{};
  }
  // The guest decides how often it polls input, and some titles poll far more
  // than once per emulated frame. Treating a poll sooner than 1/240 s as
  // "nothing happened" left the travel untouched but still advanced the
  // driver's poll clock, so a fast-polling guest never accumulated enough
  // elapsed time and the camera did not move at all. Consume only the travel
  // that fits in the actual elapsed time instead: frequent polls then deliver
  // the same total rotation as sparse ones, just in smaller pieces.
  if (!(dt_seconds > 0.0f) || !std::isfinite(dt_seconds)) {
    return IOSTouchPoint{};
  }
  const float safe_dt = std::min(dt_seconds, kMaxTouchLookTravelSeconds);
  const float magnitude = std::hypot(travel->x, travel->y);
  if (magnitude <= 0.0f || !std::isfinite(magnitude)) {
    *travel = IOSTouchPoint{};
    return IOSTouchPoint{};
  }
  const float exact_stick = magnitude / safe_dt;
  if (exact_stick < kMinTouchLookEffectiveStick) {
    return IOSTouchPoint{};
  }
  const float effective_stick = std::min(exact_stick, 1.0f);
  const float direction_x = travel->x / magnitude;
  const float direction_y = travel->y / magnitude;
  const float consumed = effective_stick * safe_dt;
  travel->x -= direction_x * consumed;
  travel->y -= direction_y * consumed;
  if (std::hypot(travel->x, travel->y) <= 1e-6f) {
    *travel = IOSTouchPoint{};
  }
  const float stick =
      kSwipeLookMinStick + (1.0f - kSwipeLookMinStick) * effective_stick;
  return IOSTouchPoint{direction_x * stick, direction_y * stick};
}

uint8_t ResolveTouchDpadDirections(IOSTouchPoint centre, IOSTouchPoint point,
                                   float inner_radius, uint8_t previous) {
  const float dx = point.x - centre.x;
  const float dy = point.y - centre.y;
  if (dx * dx + dy * dy <= inner_radius * inner_radius) {
    return previous;
  }
  // Wedges of 45 degrees from right, clockwise (y grows downwards).
  constexpr float kPi = 3.14159265358979f;
  const float angle = std::atan2(dy, dx);
  int wedge = int(std::lround(angle / (kPi / 4.0f)));
  wedge = (wedge % 8 + 8) % 8;
  static constexpr uint8_t kWedges[8] = {
      kIOSTouchDpadRight, kIOSTouchDpadRight | kIOSTouchDpadDown,
      kIOSTouchDpadDown,  kIOSTouchDpadDown | kIOSTouchDpadLeft,
      kIOSTouchDpadLeft,  kIOSTouchDpadLeft | kIOSTouchDpadUp,
      kIOSTouchDpadUp,    kIOSTouchDpadUp | kIOSTouchDpadRight,
  };
  return kWedges[wedge];
}

uint16_t TouchDpadButtons(uint8_t directions) {
  uint16_t buttons = 0;
  if (directions & kIOSTouchDpadUp) {
    buttons |= X_INPUT_GAMEPAD_DPAD_UP;
  }
  if (directions & kIOSTouchDpadDown) {
    buttons |= X_INPUT_GAMEPAD_DPAD_DOWN;
  }
  if (directions & kIOSTouchDpadLeft) {
    buttons |= X_INPUT_GAMEPAD_DPAD_LEFT;
  }
  if (directions & kIOSTouchDpadRight) {
    buttons |= X_INPUT_GAMEPAD_DPAD_RIGHT;
  }
  return buttons;
}

float TouchComboStickRadius(const IOSTouchRect& resolved_frame) {
  return std::min(resolved_frame.width, resolved_frame.height) *
         kTouchComboStickRadiusFraction;
}

IOSTouchDpadCross FindTouchDpadCross(
    const std::vector<IOSTouchControlDefinition>& controls,
    const std::vector<IOSTouchRect>& resolved_frames) {
  IOSTouchDpadCross cross;
  const size_t count = std::min(controls.size(), resolved_frames.size());
  for (size_t i = 0; i < count; ++i) {
    if (!TouchControlSlides(controls[i])) {
      continue;
    }
    int slot = -1;
    switch (controls[i].action) {
      case IOSTouchAction::kDpadUp:
        slot = 0;
        break;
      case IOSTouchAction::kDpadDown:
        slot = 1;
        break;
      case IOSTouchAction::kDpadLeft:
        slot = 2;
        break;
      case IOSTouchAction::kDpadRight:
        slot = 3;
        break;
      default:
        break;
    }
    if (slot < 0) {
      continue;
    }
    if (cross.arrows[slot] >= 0) {
      return IOSTouchDpadCross{};  // two of one arrow: not one D-pad
    }
    cross.arrows[slot] = int(i);
  }
  IOSTouchPoint centres[4];
  for (int slot = 0; slot < 4; ++slot) {
    if (cross.arrows[slot] < 0) {
      return IOSTouchDpadCross{};
    }
    const IOSTouchRect& frame = resolved_frames[cross.arrows[slot]];
    centres[slot] = {frame.x + frame.width * 0.5f,
                     frame.y + frame.height * 0.5f};
  }
  // Up above down, left of right, or they are not laid out as a cross.
  if (centres[0].y >= centres[1].y || centres[2].x >= centres[3].x) {
    return IOSTouchDpadCross{};
  }
  cross.centre = {(centres[2].x + centres[3].x) * 0.5f,
                  (centres[0].y + centres[1].y) * 0.5f};
  float nearest = std::numeric_limits<float>::infinity(), farthest = 0.0f;
  for (int slot = 0; slot < 4; ++slot) {
    const IOSTouchRect& frame = resolved_frames[cross.arrows[slot]];
    const float distance = std::hypot(centres[slot].x - cross.centre.x,
                                      centres[slot].y - cross.centre.y);
    nearest = std::min(nearest, distance);
    farthest = std::max(farthest,
                        distance + std::max(frame.width, frame.height) * 0.5f);
  }
  cross.inner_radius = nearest * 0.5f;
  cross.outer_radius = farthest + kTouchHitMarginPoints;
  cross.valid = true;
  return cross;
}

uint8_t ResolveTouchDpadCrossDirections(const IOSTouchDpadCross& cross,
                                        IOSTouchPoint point, uint8_t previous) {
  if (!cross.valid) {
    return 0;
  }
  const float dx = point.x - cross.centre.x;
  const float dy = point.y - cross.centre.y;
  if (dx * dx + dy * dy > cross.outer_radius * cross.outer_radius) {
    return 0;
  }
  return ResolveTouchDpadDirections(cross.centre, point, cross.inner_radius,
                                    previous);
}

IOSTouchComboSubzone ResolveTouchComboSubzone(
    const IOSTouchControlDefinition& control,
    const IOSTouchRect& resolved_frame, IOSTouchPoint point) {
  if (!control.move_with_dpad_ring ||
      control.type != IOSTouchControlType::kMoveStick) {
    return IOSTouchComboSubzone::kStick;
  }
  if (resolved_frame.width <= 0.0f || resolved_frame.height <= 0.0f) {
    return IOSTouchComboSubzone::kStick;
  }
  const float centre_x = resolved_frame.x + resolved_frame.width * 0.5f;
  const float centre_y = resolved_frame.y + resolved_frame.height * 0.5f;
  const float short_side =
      std::min(resolved_frame.width, resolved_frame.height);
  const float stick_radius = short_side * kTouchComboStickRadiusFraction;
  const float dx = point.x - centre_x;
  const float dy = point.y - centre_y;
  const float distance_squared = dx * dx + dy * dy;
  if (distance_squared <= stick_radius * stick_radius) {
    return IOSTouchComboSubzone::kStick;
  }
  if (std::abs(dx) > std::abs(dy)) {
    return dx > 0.0f ? IOSTouchComboSubzone::kDpadRight
                     : IOSTouchComboSubzone::kDpadLeft;
  }
  return dy > 0.0f ? IOSTouchComboSubzone::kDpadDown
                   : IOSTouchComboSubzone::kDpadUp;
}

bool TouchControlContainsPoint(const IOSTouchControlDefinition& control,
                               const IOSTouchRect& resolved_frame,
                               IOSTouchPoint point) {
  if (!IOSTouchRectContainsPoint(resolved_frame, point)) {
    return false;
  }
  if (control.move_with_dpad_ring &&
      control.type == IOSTouchControlType::kMoveStick) {
    return true;
  }
  if (control.shape != IOSTouchControlShape::kCircle) {
    return true;
  }

  const float width = resolved_frame.width;
  const float height = resolved_frame.height;
  if (width <= 0.0f || height <= 0.0f) {
    return false;
  }

  const float radius = std::min(width, height) * 0.5f;
  if (width >= height) {
    if (point.x >= resolved_frame.x + radius &&
        point.x <= resolved_frame.x + width - radius) {
      return true;
    }
    const float center_y = resolved_frame.y + height * 0.5f;
    const float left_center_x = resolved_frame.x + radius;
    const float right_center_x = resolved_frame.x + width - radius;
    const float left_dx = point.x - left_center_x;
    const float right_dx = point.x - right_center_x;
    const float dy = point.y - center_y;
    return left_dx * left_dx + dy * dy <= radius * radius ||
           right_dx * right_dx + dy * dy <= radius * radius;
  }

  if (point.y >= resolved_frame.y + radius &&
      point.y <= resolved_frame.y + height - radius) {
    return true;
  }
  const float center_x = resolved_frame.x + width * 0.5f;
  const float top_center_y = resolved_frame.y + radius;
  const float bottom_center_y = resolved_frame.y + height - radius;
  const float dx = point.x - center_x;
  const float top_dy = point.y - top_center_y;
  const float bottom_dy = point.y - bottom_center_y;
  return dx * dx + top_dy * top_dy <= radius * radius ||
         dx * dx + bottom_dy * bottom_dy <= radius * radius;
}

float TouchControlDistanceOutside(const IOSTouchControlDefinition& control,
                                  const IOSTouchRect& resolved_frame,
                                  IOSTouchPoint point) {
  const float width = resolved_frame.width;
  const float height = resolved_frame.height;
  if (width <= 0.0f || height <= 0.0f) {
    return std::numeric_limits<float>::infinity();
  }
  const bool whole_frame = control.shape != IOSTouchControlShape::kCircle ||
                           (control.move_with_dpad_ring &&
                            control.type == IOSTouchControlType::kMoveStick);
  if (whole_frame) {
    const float dx = std::max({resolved_frame.x - point.x, 0.0f,
                               point.x - (resolved_frame.x + width)});
    const float dy = std::max({resolved_frame.y - point.y, 0.0f,
                               point.y - (resolved_frame.y + height)});
    return std::hypot(dx, dy);
  }
  // A circle, or a capsule along its long side: the distance to its middle
  // line, less its radius.
  const float radius = std::min(width, height) * 0.5f;
  const float centre_x = resolved_frame.x + width * 0.5f;
  const float centre_y = resolved_frame.y + height * 0.5f;
  const float half_x = std::max(width * 0.5f - radius, 0.0f);
  const float half_y = std::max(height * 0.5f - radius, 0.0f);
  const float dx = std::max(std::abs(point.x - centre_x) - half_x, 0.0f);
  const float dy = std::max(std::abs(point.y - centre_y) - half_y, 0.0f);
  return std::max(std::hypot(dx, dy) - radius, 0.0f);
}

float TouchControlHitMargin(const IOSTouchControlDefinition& control) {
  return control.type == IOSTouchControlType::kActionButton
             ? kTouchHitMarginPoints
             : 0.0f;
}

bool TouchControlHitContainsPoint(const IOSTouchControlDefinition& control,
                                  const IOSTouchRect& resolved_frame,
                                  IOSTouchPoint point) {
  if (TouchControlContainsPoint(control, resolved_frame, point)) {
    return true;
  }
  const float margin = TouchControlHitMargin(control);
  return margin > 0.0f &&
         TouchControlDistanceOutside(control, resolved_frame, point) <= margin;
}

int ResolveTouchControlAtPoint(
    const std::vector<IOSTouchControlDefinition>& controls,
    const std::vector<IOSTouchRect>& resolved_frames, IOSTouchPoint point,
    const std::vector<bool>& skip) {
  const size_t count = std::min(controls.size(), resolved_frames.size());
  auto centre_distance = [&](size_t i) {
    const IOSTouchRect& frame = resolved_frames[i];
    return std::hypot(point.x - (frame.x + frame.width * 0.5f),
                      point.y - (frame.y + frame.height * 0.5f));
  };
  int drawn = -1, margin = -1, look = -1;
  float drawn_distance = 0.0f, margin_distance = 0.0f;
  for (size_t i = 0; i < count; ++i) {
    if (i < skip.size() && skip[i]) {
      continue;
    }
    const IOSTouchControlDefinition& control = controls[i];
    const IOSTouchRect& frame = resolved_frames[i];
    if (TouchControlContainsPoint(control, frame, point)) {
      if (control.type == IOSTouchControlType::kLookSwipeZone) {
        if (look < 0 ||
            control.capture_priority > controls[look].capture_priority) {
          look = int(i);
        }
        continue;
      }
      const float distance = centre_distance(i);
      if (drawn < 0 ||
          control.capture_priority > controls[drawn].capture_priority ||
          (control.capture_priority == controls[drawn].capture_priority &&
           distance < drawn_distance)) {
        drawn = int(i);
        drawn_distance = distance;
      }
      continue;
    }
    const float room = TouchControlHitMargin(control);
    if (room <= 0.0f) {
      continue;
    }
    const float outside = TouchControlDistanceOutside(control, frame, point);
    if (outside > room) {
      continue;
    }
    if (margin < 0 || outside < margin_distance ||
        (outside == margin_distance &&
         control.capture_priority > controls[margin].capture_priority)) {
      margin = int(i);
      margin_distance = outside;
    }
  }
  return drawn >= 0 ? drawn : margin >= 0 ? margin : look;
}

bool TouchControlIsFaceButton(const IOSTouchControlDefinition& control) {
  if (control.type != IOSTouchControlType::kActionButton) {
    return false;
  }
  switch (control.action) {
    case IOSTouchAction::kButtonA:
    case IOSTouchAction::kButtonB:
    case IOSTouchAction::kButtonX:
    case IOSTouchAction::kButtonY:
      return true;
    default:
      return false;
  }
}

bool TouchControlSlides(const IOSTouchControlDefinition& control) {
  if (control.type != IOSTouchControlType::kActionButton ||
      control.hold_while_captured ||
      TouchInteractionBehaviorConfigured(control.secondary_behavior)) {
    return false;
  }
  switch (control.action) {
    case IOSTouchAction::kDpadUp:
    case IOSTouchAction::kDpadDown:
    case IOSTouchAction::kDpadLeft:
    case IOSTouchAction::kDpadRight:
      return true;
    default:
      return TouchControlIsFaceButton(control);
  }
}

IOSTouchSlideTarget ResolveTouchSlideTarget(
    const std::vector<IOSTouchControlDefinition>& controls,
    const std::vector<IOSTouchRect>& resolved_frames, IOSTouchPoint point,
    const std::vector<bool>& skip) {
  IOSTouchSlideTarget target;
  const size_t count = std::min(controls.size(), resolved_frames.size());
  int nearest = -1, second = -1;
  float nearest_distance = 0.0f, second_distance = 0.0f;
  for (size_t i = 0; i < count; ++i) {
    if ((i < skip.size() && skip[i]) || !TouchControlSlides(controls[i])) {
      continue;
    }
    const float outside =
        TouchControlContainsPoint(controls[i], resolved_frames[i], point)
            ? 0.0f
            : TouchControlDistanceOutside(controls[i], resolved_frames[i],
                                          point);
    if (outside > TouchControlHitMargin(controls[i])) {
      continue;
    }
    if (nearest < 0 || outside < nearest_distance) {
      second = nearest;
      second_distance = nearest_distance;
      nearest = int(i);
      nearest_distance = outside;
    } else if (second < 0 || outside < second_distance) {
      second = int(i);
      second_distance = outside;
    }
  }
  target.primary = nearest;
  if (nearest >= 0 && nearest_distance > 0.0f && second >= 0 &&
      TouchControlIsFaceButton(controls[nearest]) &&
      TouchControlIsFaceButton(controls[second])) {
    target.chord = second;
  }
  return target;
}

int16_t TouchAxisFromUnit(float unit_value) {
  const float clamped_value = std::clamp(unit_value, -1.0f, 1.0f);
  return static_cast<int16_t>(std::lround(clamped_value * kTouchAxisMax));
}

bool TouchStatesEqualIgnoringPacket(const IOSTouchResolvedState& left,
                                    const IOSTouchResolvedState& right) {
  return left.buttons == right.buttons &&
         left.left_trigger == right.left_trigger &&
         left.right_trigger == right.right_trigger &&
         left.thumb_lx == right.thumb_lx && left.thumb_ly == right.thumb_ly &&
         left.thumb_rx == right.thumb_rx && left.thumb_ry == right.thumb_ry &&
         left.swipe_look_stick == right.swipe_look_stick &&
         left.gameplay_enabled == right.gameplay_enabled &&
         left.pause_requested == right.pause_requested;
}

void ApplyTouchActionMapping(const IOSTouchControlDefinition& control,
                             IOSTouchResolvedState* state) {
  if (!state) {
    return;
  }
  state->buttons |= control.mapped_buttons;
  state->left_trigger =
      std::max(state->left_trigger, control.mapped_left_trigger);
  state->right_trigger =
      std::max(state->right_trigger, control.mapped_right_trigger);
}

void ApplyTouchActionMappingForAction(IOSTouchAction action,
                                      IOSTouchResolvedState* state) {
  IOSTouchControlDefinition control;
  ConfigureIOSTouchControlAction(action, &control);
  ApplyTouchActionMapping(control, state);
}

bool TouchInteractionBehaviorConfigured(
    const IOSTouchInteractionBehavior& behavior) {
  return behavior.trigger != IOSTouchInteractionTrigger::kNone &&
         (behavior.action != IOSTouchAction::kNone ||
          behavior.analog_output != IOSTouchAnalogOutput::kNone ||
          behavior.enables_relative_look);
}

IOSTouchInteractionBehaviorState ResolveTouchInteractionBehaviorState(
    const IOSTouchInteractionBehavior& behavior,
    const IOSTouchInputCapture& capture, double current_time) {
  IOSTouchInteractionBehaviorState state;
  if (!TouchInteractionBehaviorConfigured(behavior) ||
      capture.began_time <= 0.0) {
    return state;
  }

  const float elapsed_seconds =
      static_cast<float>(current_time - capture.began_time);
  switch (behavior.trigger) {
    case IOSTouchInteractionTrigger::kHold: {
      const float hold_seconds = std::clamp(behavior.hold_seconds, 0.05f, 1.0f);
      if (elapsed_seconds < hold_seconds) {
        return state;
      }
    } break;
    case IOSTouchInteractionTrigger::kHoldDrag: {
      const float hold_seconds = std::clamp(behavior.hold_seconds, 0.05f, 1.0f);
      if (elapsed_seconds < hold_seconds) {
        return state;
      }
      const float drag_distance =
          std::hypot(capture.current_point.x - capture.anchor_point.x,
                     capture.current_point.y - capture.anchor_point.y);
      if (drag_distance <
          std::clamp(behavior.drag_threshold_points, 2.0f, 96.0f)) {
        return state;
      }
    } break;
    case IOSTouchInteractionTrigger::kDoubleTap:
    case IOSTouchInteractionTrigger::kDoubleTapForward:
    case IOSTouchInteractionTrigger::kNone:
    default:
      return state;
  }

  state.active = true;
  state.analog_output = behavior.analog_output;
  state.analog_tuning = behavior.analog_tuning;
  state.enables_relative_look = behavior.enables_relative_look;
  state.relative_look_scale =
      std::clamp(behavior.relative_look_scale, 0.1f, 2.0f);
  if (state.analog_output == IOSTouchAnalogOutput::kNone &&
      behavior.enables_relative_look) {
    state.analog_output = IOSTouchAnalogOutput::kLook;
    state.analog_tuning.horizontal_scale = state.relative_look_scale;
    state.analog_tuning.vertical_scale = state.relative_look_scale;
  }
  if (state.analog_output == IOSTouchAnalogOutput::kLook) {
    state.enables_relative_look = true;
    state.analog_tuning.horizontal_scale =
        std::clamp(state.analog_tuning.horizontal_scale, 0.1f, 4.0f);
    state.analog_tuning.vertical_scale =
        std::clamp(state.analog_tuning.vertical_scale, 0.1f, 4.0f);
  }
  return state;
}

bool TouchControlUsesDeferredPrimaryTap(
    const IOSTouchControlDefinition& control) {
  return control.type == IOSTouchControlType::kActionButton &&
         !control.hold_while_captured &&
         (control.secondary_behavior.trigger ==
              IOSTouchInteractionTrigger::kHold ||
          control.secondary_behavior.trigger ==
              IOSTouchInteractionTrigger::kHoldDrag) &&
         TouchInteractionBehaviorConfigured(control.secondary_behavior);
}

IOSTouchPoint MoveStickUnitVectorForCapture(
    const IOSTouchControlDefinition& control, const IOSTouchRect& frame,
    const IOSTouchInputCapture& capture) {
  const float outer_radius = std::min(frame.width, frame.height) *
                             std::max(control.activation_radius, 0.24f);
  IOSTouchPoint delta{capture.current_point.x - capture.anchor_point.x,
                      capture.current_point.y - capture.anchor_point.y};
  const float distance = std::hypot(delta.x, delta.y);
  if (distance > outer_radius && distance > 0.0f) {
    const float scale = outer_radius / distance;
    delta.x *= scale;
    delta.y *= scale;
  }

  float normalized_x = outer_radius > 0.0f ? delta.x / outer_radius : 0.0f;
  float normalized_y = outer_radius > 0.0f ? delta.y / outer_radius : 0.0f;
  const float magnitude =
      std::sqrt(normalized_x * normalized_x + normalized_y * normalized_y);
  if (magnitude < control.deadzone || magnitude <= 0.0f) {
    return IOSTouchPoint{};
  }
  const float rescaled_magnitude =
      std::clamp((magnitude - control.deadzone) /
                     std::max(1.0f - control.deadzone, 0.001f),
                 0.0f, 1.0f);
  normalized_x = normalized_x / magnitude * rescaled_magnitude;
  normalized_y = normalized_y / magnitude * rescaled_magnitude;
  return ApplyTouchAnalogTuningImpl(IOSTouchPoint{normalized_x, normalized_y},
                                    control.analog_tuning, false, 0.0f);
}

bool MoveStickCaptureQualifiesForDoubleTapForward(
    const IOSTouchControlDefinition& control, const IOSTouchRect& frame,
    const IOSTouchInputCapture& capture, double current_time) {
  if (capture.began_time <= 0.0 ||
      (current_time - capture.began_time) > kMoveStickDoubleTapMaxSeconds) {
    return false;
  }
  const IOSTouchPoint unit =
      MoveStickUnitVectorForCapture(control, frame, capture);
  return unit.y <= -kMoveStickDoubleTapForwardThreshold &&
         std::abs(unit.x) <= kMoveStickDoubleTapLateralThreshold;
}

}  // namespace xe::hid::touch
