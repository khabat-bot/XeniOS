/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2026 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include "xenia/hid/touch/touch_layout_ios.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

#include "third_party/catch/include/catch.hpp"
#include "xenia/hid/input.h"
#include "xenia/hid/touch/touch_camera_hook.h"
#include "xenia/hid/touch/touch_input_resolver.h"
#include "xenia/hid/touch/touch_layout_editor.h"

namespace xe::hid::touch::test {
namespace {

const IOSTouchControlDefinition* FindControlByAction(
    const IOSTouchLayoutModel& layout, IOSTouchAction action) {
  auto it = std::find_if(layout.controls.begin(), layout.controls.end(),
                         [action](const IOSTouchControlDefinition& control) {
                           return control.action == action;
                         });
  return it == layout.controls.end() ? nullptr : &*it;
}

}  // namespace

TEST_CASE("Default iOS FPS touch layout is valid") {
  IOSTouchLayoutModel layout = CreateDefaultIOSFPSLayoutModel();

  REQUIRE(IsValidIOSTouchLayoutModel(layout));
  REQUIRE_FALSE(layout.layout_id.empty());
  REQUIRE(layout.controls.size() >= 6);
  REQUIRE(FindControlByAction(layout, IOSTouchAction::kMove) != nullptr);
  REQUIRE(FindControlByAction(layout, IOSTouchAction::kLook) != nullptr);
  REQUIRE(FindControlByAction(layout, IOSTouchAction::kButtonA) != nullptr);
  REQUIRE(FindControlByAction(layout, IOSTouchAction::kRightTrigger) !=
          nullptr);
}

TEST_CASE("Touch action mapping updates XInput output fields") {
  IOSTouchControlDefinition control;

  REQUIRE(ConfigureIOSTouchControlAction(IOSTouchAction::kButtonA, &control));
  REQUIRE(control.mapped_buttons == X_INPUT_GAMEPAD_A);
  REQUIRE(control.mapped_left_trigger == 0);
  REQUIRE(control.mapped_right_trigger == 0);

  REQUIRE(
      ConfigureIOSTouchControlAction(IOSTouchAction::kLeftTrigger, &control));
  REQUIRE(control.mapped_buttons == 0);
  REQUIRE(control.mapped_left_trigger == 0xFF);
  REQUIRE(control.mapped_right_trigger == 0);
  REQUIRE(control.drag_output == IOSTouchAnalogOutput::kLook);
  REQUIRE(control.analog_tuning.horizontal_scale == Approx(0.80f));

  REQUIRE(
      ConfigureIOSTouchControlAction(IOSTouchAction::kRightTrigger, &control));
  REQUIRE(control.mapped_buttons == 0);
  REQUIRE(control.mapped_left_trigger == 0);
  REQUIRE(control.mapped_right_trigger == 0xFF);
  REQUIRE(control.drag_output == IOSTouchAnalogOutput::kLook);
  REQUIRE(control.analog_tuning.horizontal_scale == Approx(0.92f));
}

TEST_CASE("Touch input resolver hit-tests rounded and circular controls") {
  IOSTouchControlDefinition control;
  control.shape = IOSTouchControlShape::kCircle;
  const IOSTouchRect square_frame{0.0f, 0.0f, 100.0f, 100.0f};

  REQUIRE(TouchControlContainsPoint(control, square_frame,
                                    IOSTouchPoint{50.0f, 50.0f}));
  REQUIRE_FALSE(TouchControlContainsPoint(control, square_frame,
                                          IOSTouchPoint{1.0f, 1.0f}));

  const IOSTouchRect capsule_frame{0.0f, 0.0f, 160.0f, 80.0f};
  REQUIRE(TouchControlContainsPoint(control, capsule_frame,
                                    IOSTouchPoint{80.0f, 40.0f}));
  REQUIRE_FALSE(TouchControlContainsPoint(control, capsule_frame,
                                          IOSTouchPoint{5.0f, 5.0f}));

  control.shape = IOSTouchControlShape::kRoundedRect;
  REQUIRE(TouchControlContainsPoint(control, square_frame,
                                    IOSTouchPoint{1.0f, 1.0f}));
  REQUIRE_FALSE(TouchControlContainsPoint(control, square_frame,
                                          IOSTouchPoint{101.0f, 50.0f}));
}

TEST_CASE("Touch input resolver resolves Move and D-pad combo zones") {
  IOSTouchControlDefinition control;
  control.type = IOSTouchControlType::kMoveStick;
  control.move_with_dpad_ring = true;
  const IOSTouchRect frame{0.0f, 0.0f, 100.0f, 100.0f};

  REQUIRE(
      ResolveTouchComboSubzone(control, frame, IOSTouchPoint{50.0f, 50.0f}) ==
      IOSTouchComboSubzone::kStick);
  REQUIRE(
      ResolveTouchComboSubzone(control, frame, IOSTouchPoint{50.0f, 5.0f}) ==
      IOSTouchComboSubzone::kDpadUp);
  REQUIRE(
      ResolveTouchComboSubzone(control, frame, IOSTouchPoint{50.0f, 95.0f}) ==
      IOSTouchComboSubzone::kDpadDown);
  REQUIRE(
      ResolveTouchComboSubzone(control, frame, IOSTouchPoint{5.0f, 50.0f}) ==
      IOSTouchComboSubzone::kDpadLeft);
  REQUIRE(
      ResolveTouchComboSubzone(control, frame, IOSTouchPoint{95.0f, 50.0f}) ==
      IOSTouchComboSubzone::kDpadRight);

  control.move_with_dpad_ring = false;
  REQUIRE(
      ResolveTouchComboSubzone(control, frame, IOSTouchPoint{95.0f, 50.0f}) ==
      IOSTouchComboSubzone::kStick);
}

TEST_CASE("Touch input resolver maps actions to XInput state") {
  IOSTouchResolvedState state;

  ApplyTouchActionMappingForAction(IOSTouchAction::kButtonA, &state);
  REQUIRE(state.buttons == X_INPUT_GAMEPAD_A);
  REQUIRE(state.left_trigger == 0);
  REQUIRE(state.right_trigger == 0);

  ApplyTouchActionMappingForAction(IOSTouchAction::kLeftTrigger, &state);
  REQUIRE(state.buttons == X_INPUT_GAMEPAD_A);
  REQUIRE(state.left_trigger == 0xFF);
  REQUIRE(state.right_trigger == 0);

  IOSTouchControlDefinition control;
  REQUIRE(
      ConfigureIOSTouchControlAction(IOSTouchAction::kRightBumper, &control));
  ApplyTouchActionMapping(control, &state);
  REQUIRE(state.buttons ==
          (X_INPUT_GAMEPAD_A | X_INPUT_GAMEPAD_RIGHT_SHOULDER));
}

TEST_CASE("Touch input resolver clamps swipe-look vectors") {
  IOSTouchPoint clamped = TouchSwipeLookVectorForDelta(
      IOSTouchPoint{12.0f, -3.0f}, 2.0f, 4.0f, 1.5f);
  REQUIRE(clamped.x == Approx(1.0f));
  REQUIRE(clamped.y == Approx(1.0f));

  IOSTouchPoint scaled =
      TouchSwipeLookVectorForDelta(IOSTouchPoint{2.0f, 1.0f}, 0.5f, 4.0f, 2.0f);
  REQUIRE(scaled.x == Approx(0.25f));
  REQUIRE(scaled.y == Approx(-0.25f));
}

TEST_CASE("Swipe look travel scale reaches full stick at a natural swipe speed") {
  IOSTouchAnalogTuning tuning;
  // Swipe Distance 3.5 pt, Look Strength at maximum (2x): full stick needs
  // about 420 pt/s, and the queued travel for that speed is one 60 Hz frame.
  const IOSTouchPoint travel =
      TouchSwipeLookTravelForDelta(IOSTouchPoint{7.0f, 0.0f}, 2.0f, 3.5f,
                                   1.0f, tuning);
  REQUIRE(travel.x == Approx(1.0f / 60.0f));
  REQUIRE(travel.y == Approx(0.0f));

  IOSTouchPoint queued = travel;
  const IOSTouchPoint output =
      ConsumeTouchLookTravel(&queued, 1.0f / 60.0f);
  REQUIRE(output.x == Approx(1.0f));
  REQUIRE(queued.x == Approx(0.0f));

  // A slow drag queues proportionally less travel.
  const IOSTouchPoint slow =
      TouchSwipeLookTravelForDelta(IOSTouchPoint{0.875f, 0.0f}, 2.0f, 3.5f,
                                   1.0f, tuning);
  REQUIRE(slow.x == Approx(0.125f / 60.0f));
}

TEST_CASE("Direct camera maps finger travel to camera degrees") {
  IOSTouchAnalogTuning tuning;
  const auto degrees = TouchDirectCameraDegreesForDelta(
      IOSTouchPoint{12.0f, -12.0f}, 1.0f, 12.0f, 1.0f, tuning);
  REQUIRE(degrees.x == Approx(3.0f));
  REQUIRE(degrees.y == Approx(-3.0f));

  // Look Strength and Swipe Distance scale the same way as swipe look.
  const auto strong = TouchDirectCameraDegreesForDelta(
      IOSTouchPoint{12.0f, 0.0f}, 2.0f, 12.0f, 1.0f, tuning);
  REQUIRE(strong.x == Approx(6.0f));
  const auto close = TouchDirectCameraDegreesForDelta(
      IOSTouchPoint{12.0f, 0.0f}, 1.0f, 6.0f, 1.0f, tuning);
  REQUIRE(close.x == Approx(6.0f));

  tuning.horizontal_scale = 0.5f;
  tuning.vertical_scale = 0.75f;
  tuning.invert_x = true;
  tuning.invert_y = true;
  const auto inverted = TouchDirectCameraDegreesForDelta(
      IOSTouchPoint{12.0f, -12.0f}, 1.0f, 12.0f, 2.0f, tuning);
  REQUIRE(inverted.x == Approx(-1.5f));
  REQUIRE(inverted.y == Approx(4.5f));
}

TEST_CASE("Direct camera scales for zoom and follows a moved cg_fov") {
  const auto unzoomed = ScaleIOSTouchCameraForFov({3.0f, 1.0f}, 1.0f);
  REQUIRE(unzoomed.x == Approx(3.0f));
  REQUIRE(unzoomed.y == Approx(1.0f));

  const auto zoomed = ScaleIOSTouchCameraForFov({3.0f, 1.0f}, 0.5f);
  REQUIRE(zoomed.x == Approx(3.0f * 0.475f));
  REQUIRE(zoomed.y == Approx(1.0f * 0.475f));

  const auto invalid = ScaleIOSTouchCameraForFov({3.0f, 1.0f}, 0.0f);
  REQUIRE(invalid.x == Approx(3.0f));
  const auto above_one = ScaleIOSTouchCameraForFov({3.0f, 1.0f}, 1.5f);
  REQUIRE(above_one.x == Approx(3.0f));

  REQUIRE(kCameraBuilds.size() == 2);
  REQUIRE(kCameraBuilds[0].yaw_offset != kCameraBuilds[1].yaw_offset);

  // A title update can move the data section: the cg_fov name is found in the
  // image and every camera address moves with it. The TU0 single-player hash
  // picks the single-player table even though the name is far from the TU7
  // reference.
  const uint32_t image_base = 0x82000000;
  std::vector<uint8_t> image(0x2000, 0);
  const size_t cg_fov_offset = 0x1800;
  std::memcpy(image.data() + cg_fov_offset, "cg_fov", sizeof("cg_fov"));
  const uint32_t moved = image_base + uint32_t(cg_fov_offset);
  const auto shifted = ResolveIOSTouchCameraAddresses(
      image.data(), image.size(), image_base, 0x0BDCF02C29127A3DULL);
  REQUIRE(shifted.valid);
  REQUIRE(shifted.build == &kCameraBuilds[0]);
  REQUIRE(shifted.cg_fov_address == moved);
  const int64_t shift =
      int64_t(moved) - int64_t(kCameraBuilds[0].cg_fov_address);
  REQUIRE(shifted.shift == shift);
  REQUIRE(shifted.base_pointer_address ==
          static_cast<uint32_t>(int64_t(kCameraBuilds[0].base_pointer_address) +
                                shift));
  REQUIRE(shifted.fovscale_address ==
          static_cast<uint32_t>(int64_t(kCameraBuilds[0].fovscale_address) +
                                shift));

  // With no known module hash, the table whose reference is nearest wins.
  const auto nearest = ResolveIOSTouchCameraAddresses(
      image.data(), image.size(), image_base, 0);
  REQUIRE(nearest.valid);
  REQUIRE(nearest.cg_fov_address == moved);

  // A title update that leaves the name at its reference address needs no
  // scan: the reference TU7 table is exact.
  std::vector<uint8_t> exact_image(
      size_t(kCameraBuilds[0].cg_fov_address - image_base) + 0x20, 0);
  std::memcpy(exact_image.data() +
                  (kCameraBuilds[0].cg_fov_address - image_base),
              "cg_fov", sizeof("cg_fov"));
  const auto exact = ResolveIOSTouchCameraAddresses(
      exact_image.data(), exact_image.size(), image_base, 0);
  REQUIRE(exact.valid);
  REQUIRE(exact.build == &kCameraBuilds[0]);
  REQUIRE(exact.shift == 0);
  REQUIRE(exact.base_pointer_address == kCameraBuilds[0].base_pointer_address);
  REQUIRE(exact.fovscale_address == kCameraBuilds[0].fovscale_address);

  // No cg_fov in the image: no direct camera.
  std::vector<uint8_t> empty_image(0x2000, 0);
  REQUIRE_FALSE(ResolveIOSTouchCameraAddresses(
                    empty_image.data(), empty_image.size(), image_base, 0)
                    .valid);
}

TEST_CASE("Direct camera degree accumulator consumes and clamps") {
  IOSTouchRuntimeModel model;
  REQUIRE_FALSE(model.DirectCameraActive());
  model.SetDirectCameraActive(true);
  REQUIRE(model.DirectCameraActive());

  model.AddCameraLookDegrees({10.0f, 0.0f});
  model.AddCameraLookDegrees({5.0f, 2.0f});
  const IOSTouchPoint degrees = model.ConsumeCameraLookDegrees();
  REQUIRE(degrees.x == Approx(15.0f));
  REQUIRE(degrees.y == Approx(2.0f));
  REQUIRE(model.ConsumeCameraLookDegrees().x == Approx(0.0f));

  model.AddCameraLookDegrees({360.0f, 0.0f});
  REQUIRE(model.ConsumeCameraLookDegrees().x == Approx(180.0f));
}

TEST_CASE("Swipe look keeps the same speed across touch sample rates") {
  const IOSTouchAnalogTuning tuning;
  const auto simulate = [&](double step) {
    IOSTouchSwipeLook look;
    double time = 1.0;
    look.AddSample({2.0f, 0.0f}, time, 1.0 / 60.0, 0.25f);
    // At 390 pt/s, a batched 30 Hz sample exceeds 8 points, but the
    // actual speed is below the full-stick threshold of 480 pt/s.
    while (time + step <= 1.10 + 1e-9) {
      time += step;
      look.AddSample({static_cast<float>(390.0 * step), 0.0f}, time, step,
                     0.25f);
    }
    // Probe just before the next sample as well as after delivery. Even the
    // slowest delivery must not dip between reports of constant motion.
    const auto stick = look.StickAt(time, tuning, 8.0f, 1.0f, 1.0f, 0.5f);
    REQUIRE(look.StickAt(time + step, tuning, 8.0f, 1.0f, 1.0f, 0.5f).x ==
            Approx(stick.x));
    return stick;
  };
  const auto hz60 = simulate(1.0 / 60.0);
  const auto hz120 = simulate(1.0 / 120.0);
  const auto hz240 = simulate(1.0 / 240.0);
  const auto batched = simulate(1.0 / 30.0);
  REQUIRE(hz60.x > 0.52f);
  REQUIRE(hz60.x < 0.53f);
  REQUIRE(hz120.x == Approx(hz60.x));
  REQUIRE(hz240.x == Approx(hz60.x));
  REQUIRE(batched.x == Approx(hz60.x));
  REQUIRE(hz120.y == Approx(0.0f));
}

TEST_CASE("Swipe look decays when stationary and reverses without stale motion") {
  const IOSTouchAnalogTuning tuning;
  IOSTouchSwipeLook look;
  constexpr double kInterval = 1.0 / 120.0;
  look.AddSample({1.0f, 0.0f}, 1.0, kInterval, 0.75f);
  const auto read = [&](double time) {
    return look.StickAt(time, tuning, 12.0f, 1.0f, 1.0f, 1.0f);
  };
  const float initial = read(1.0).x;
  REQUIRE(initial > 0.2f);
  REQUIRE(read(1.016).x == Approx(initial));
  REQUIRE(read(1.040).x == Approx(0.2f + (initial - 0.2f) * 0.5f));
  REQUIRE(read(1.047).x == 0.0f);

  look.AddSample({-1.0f, 0.0f}, 1.0 + kInterval, kInterval, 0.75f);
  REQUIRE(read(1.0 + kInterval).x == Approx(-initial));
  look.AddSample({2.0f, 0.0f}, 1.0 + kInterval, kInterval, 0.75f);
  REQUIRE(read(1.0 + kInterval).x == Approx(-initial));
  look.AddSample({}, 1.0 + 2.0 * kInterval, kInterval, 0.75f);
  const float slowed = read(1.0 + 2.0 * kInterval).x;
  REQUIRE(slowed > -initial);
  REQUIRE(slowed < -0.2f);
  REQUIRE(read(1.0 + kInterval + 0.047).x == 0.0f);

  // The first motion after a long gap starts with its own velocity, even
  // if it is in the same direction as the old swipe.
  look.AddSample({-0.25f, 0.0f}, 2.0, kInterval, 0.75f);
  REQUIRE(read(2.0).x == Approx(-0.2f - 0.8f * (30.0f - 4.0f) / 720.0f));
}

TEST_CASE("Swipe look preserves fine aim and diagonal direction") {
  IOSTouchAnalogTuning tuning;
  IOSTouchSwipeLook look;
  look.AddSample({0.025f, 0.0f}, 1.0, 1.0 / 120.0, 0.0f);
  REQUIRE(look.StickAt(1.0, tuning, 12.0f, 1.0f, 2.0f, 1.0f).x == 0.0f);

  look = {};
  look.AddSample({0.10f, 0.0f}, 1.0, 1.0 / 120.0, 0.0f);
  const auto slow = look.StickAt(1.0, tuning, 12.0f, 1.0f, 1.0f, 1.0f);
  const auto ads = look.StickAt(1.0, tuning, 12.0f, 1.0f, 1.0f, 0.5f);
  REQUIRE(slow.x > ads.x);
  REQUIRE(ads.x > 0.0f);
  REQUIRE(ads.x == Approx(slow.x * 0.5f));

  look = {};
  look.AddSample({32.0f, 8.0f}, 1.0, 1.0 / 60.0, 0.0f);
  tuning.invert_x = true;
  tuning.max_output = 0.75f;
  const auto diagonal = look.StickAt(1.0, tuning, 12.0f, 2.0f, 1.0f, 1.0f);
  REQUIRE(diagonal.x < 0.0f);
  REQUIRE(diagonal.y == Approx(diagonal.x * 0.5f));
  REQUIRE(std::hypot(diagonal.x, diagonal.y) == Approx(0.75f));
}

TEST_CASE("Touch look travel turns into frame-rate independent stick output") {
  IOSTouchPoint travel{};
  IOSTouchPoint output = ConsumeTouchLookTravel(&travel, 1.0f / 60.0f);
  REQUIRE(output.x == Approx(0.0f));

  // 0.01 stick-seconds over one 60 Hz frame is 0.6 effective stick, raised
  // from the 0.35 base toward full stick (0.35 + 0.65 * 0.6 = 0.74), and it
  // is consumed.
  travel = IOSTouchPoint{0.01f, 0.0f};
  output = ConsumeTouchLookTravel(&travel, 1.0f / 60.0f);
  REQUIRE(output.x == Approx(0.74f));
  REQUIRE(travel.x == Approx(0.0f));

  // The same travel split over one 120 Hz frame gives the same rotation.
  travel = IOSTouchPoint{0.005f, 0.0f};
  output = ConsumeTouchLookTravel(&travel, 1.0f / 120.0f);
  REQUIRE(output.x == Approx(0.74f));
  REQUIRE(travel.x == Approx(0.0f));

  // A guest polling faster than 240 Hz must still consume travel. Dropping
  // polls that close together while advancing the poll clock left the travel
  // queued forever, so the aim did not move at a high frame rate and only
  // kicked once the frame rate dropped.
  travel = IOSTouchPoint{0.01f, 0.0f};
  output = ConsumeTouchLookTravel(&travel, 1.0f / 480.0f);
  REQUIRE(output.x == Approx(1.0f));
  REQUIRE(travel.x == Approx(0.01f - 1.0f / 480.0f));

  // Repeated fast polls drain the queued travel instead of starving it.
  for (int i = 0; i < 16; ++i) {
    output = ConsumeTouchLookTravel(&travel, 1.0f / 480.0f);
    REQUIRE(output.x >= 0.0f);
  }
  REQUIRE(std::hypot(travel.x, travel.y) < 1e-3f);

  // Small travel still clears the game deadzone instead of turning nothing:
  // 0.001 stick-seconds is 0.06 effective stick, output 0.35 + 0.65 * 0.06.
  travel = IOSTouchPoint{0.001f, 0.0f};
  output = ConsumeTouchLookTravel(&travel, 1.0f / 60.0f);
  REQUIRE(output.x == Approx(0.389f));
  REQUIRE(travel.x == Approx(0.0f));

  // Even a very slow drag (20 pt/s at Swipe Distance 4 pt, Look Strength 2x:
  // 0.042 effective stick) stays at the 0.35 base, clearly past the deadzone.
  travel = IOSTouchPoint{0.0007f, 0.0f};
  output = ConsumeTouchLookTravel(&travel, 1.0f / 60.0f);
  REQUIRE(output.x == Approx(0.35f + 0.65f * 0.042f));
  REQUIRE(travel.x == Approx(0.0f));

  // Travel far below one frame's useful amount is held, not dropped.
  travel = IOSTouchPoint{0.0001f, 0.0f};
  output = ConsumeTouchLookTravel(&travel, 1.0f / 60.0f);
  REQUIRE(output.x == Approx(0.0f));
  REQUIRE(travel.x == Approx(0.0001f));

  // A long stall is capped so the camera does not snap on resume.
  travel = IOSTouchPoint{0.0f, 0.0f};
  output = ConsumeTouchLookTravel(&travel, 1.0f / 60.0f);
  REQUIRE(output.x == Approx(0.0f));
  REQUIRE(output.y == Approx(0.0f));
}

TEST_CASE("Touch analog tuning acceleration boosts high velocity swipes") {
  IOSTouchAnalogTuning tuning;
  tuning.acceleration_scale = 1.0f;
  tuning.max_output = 1.0f;

  IOSTouchPoint normal = ApplyTouchAnalogTuningWithVelocity(
      IOSTouchPoint{0.20f, 0.0f}, tuning, 0.0f);
  IOSTouchPoint fast = ApplyTouchAnalogTuningWithVelocity(
      IOSTouchPoint{0.20f, 0.0f}, tuning, 80.0f);

  REQUIRE(normal.x == Approx(0.20f));
  REQUIRE(fast.x == Approx(0.40f));
  REQUIRE(fast.y == Approx(0.0f));
}

TEST_CASE("Touch input resolver resolves deferred and hold-drag behavior") {
  IOSTouchControlDefinition control;
  control.type = IOSTouchControlType::kActionButton;
  control.secondary_behavior.trigger = IOSTouchInteractionTrigger::kHold;
  control.secondary_behavior.action = IOSTouchAction::kButtonX;

  REQUIRE(TouchControlUsesDeferredPrimaryTap(control));
  control.hold_while_captured = true;
  REQUIRE_FALSE(TouchControlUsesDeferredPrimaryTap(control));

  IOSTouchInteractionBehavior behavior;
  behavior.trigger = IOSTouchInteractionTrigger::kHoldDrag;
  behavior.action = IOSTouchAction::kButtonY;
  behavior.enables_relative_look = true;
  behavior.relative_look_scale = 3.0f;
  behavior.hold_seconds = 0.10f;
  behavior.drag_threshold_points = 10.0f;

  IOSTouchInputCapture capture;
  capture.anchor_point = IOSTouchPoint{10.0f, 10.0f};
  capture.current_point = IOSTouchPoint{25.0f, 10.0f};
  capture.began_time = 1.0;

  IOSTouchInteractionBehaviorState state =
      ResolveTouchInteractionBehaviorState(behavior, capture, 1.20);
  REQUIRE(state.active);
  REQUIRE(state.enables_relative_look);
  REQUIRE(state.analog_output == IOSTouchAnalogOutput::kLook);
  REQUIRE(state.relative_look_scale == Approx(2.0f));
  REQUIRE(state.analog_tuning.horizontal_scale == Approx(2.0f));

  capture.current_point = IOSTouchPoint{12.0f, 10.0f};
  state = ResolveTouchInteractionBehaviorState(behavior, capture, 1.20);
  REQUIRE_FALSE(state.active);
}

TEST_CASE("Touch input resolver qualifies Move stick double-tap forward") {
  IOSTouchControlDefinition control;
  control.type = IOSTouchControlType::kMoveStick;
  control.activation_radius = 0.50f;
  control.deadzone = 0.0f;
  const IOSTouchRect frame{0.0f, 0.0f, 100.0f, 100.0f};

  IOSTouchInputCapture capture;
  capture.anchor_point = IOSTouchPoint{50.0f, 50.0f};
  capture.current_point = IOSTouchPoint{50.0f, 0.0f};
  capture.began_time = 1.0;

  REQUIRE(MoveStickCaptureQualifiesForDoubleTapForward(control, frame, capture,
                                                       1.20));
  REQUIRE_FALSE(MoveStickCaptureQualifiesForDoubleTapForward(control, frame,
                                                             capture, 1.50));

  capture.current_point = IOSTouchPoint{90.0f, 50.0f};
  REQUIRE_FALSE(MoveStickCaptureQualifiesForDoubleTapForward(control, frame,
                                                             capture, 1.20));
}

TEST_CASE("Touch input resolver compares states without packet churn") {
  IOSTouchResolvedState left;
  left.packet_number = 1;
  left.buttons = X_INPUT_GAMEPAD_A;
  left.thumb_lx = 12;
  left.gameplay_enabled = true;

  IOSTouchResolvedState right = left;
  right.packet_number = 99;
  REQUIRE(TouchStatesEqualIgnoringPacket(left, right));

  right.thumb_lx = 13;
  REQUIRE_FALSE(TouchStatesEqualIgnoringPacket(left, right));
}

TEST_CASE("Touch layout TOML round trip preserves editable model state") {
  IOSTouchLayoutModel layout = CreateDefaultIOSFPSLayoutModel();
  REQUIRE(!layout.controls.empty());
  IOSTouchControlDefinition& control = layout.controls.front();
  SetIOSTouchControlCustomLabel("  Move  ", &control);
  control.has_portrait_frame = true;
  control.portrait_normalized_frame = IOSTouchRect{0.2f, 0.3f, 0.4f, 0.5f};
  control.tint_style = IOSTouchTintStyle::kMint;
  control.analog_tuning.horizontal_scale = 1.50f;
  control.analog_tuning.vertical_scale = 0.75f;
  control.analog_tuning.acceleration_scale = 0.50f;
  control.analog_tuning.smoothing = 0.35f;
  control.held_move_scale = 0.50f;

  toml::table encoded = EncodeIOSTouchLayoutModel(layout);
  IOSTouchLayoutModel decoded;
  REQUIRE(ApplyIOSTouchLayoutModel(encoded, &decoded));

  REQUIRE(decoded.layout_id == layout.layout_id);
  REQUIRE(decoded.display_name == layout.display_name);
  REQUIRE(decoded.controls.size() == layout.controls.size());
  const IOSTouchControlDefinition& decoded_control = decoded.controls.front();
  REQUIRE(decoded_control.label == "Move");
  REQUIRE_FALSE(decoded_control.label_uses_default);
  REQUIRE(decoded_control.has_portrait_frame);
  REQUIRE(decoded_control.portrait_normalized_frame.x == Approx(0.2f));
  REQUIRE(decoded_control.portrait_normalized_frame.y == Approx(0.3f));
  REQUIRE(decoded_control.portrait_normalized_frame.width == Approx(0.4f));
  REQUIRE(decoded_control.portrait_normalized_frame.height == Approx(0.5f));
  REQUIRE(decoded_control.tint_style == IOSTouchTintStyle::kMint);
  REQUIRE(decoded_control.analog_tuning.horizontal_scale == Approx(1.50f));
  REQUIRE(decoded_control.analog_tuning.vertical_scale == Approx(0.75f));
  REQUIRE(decoded_control.analog_tuning.acceleration_scale == Approx(0.50f));
  REQUIRE(decoded_control.analog_tuning.smoothing == Approx(0.35f));
  REQUIRE(decoded_control.held_move_scale == Approx(0.50f));
}

TEST_CASE("Touch runtime model publishes resolved state snapshots") {
  IOSTouchRuntimeModel runtime_model;

  IOSTouchResolvedState state;
  state.packet_number = 7;
  state.buttons = X_INPUT_GAMEPAD_A | X_INPUT_GAMEPAD_B;
  state.left_trigger = 31;
  state.right_trigger = 255;
  state.thumb_lx = -1234;
  state.thumb_ly = 5678;
  state.gameplay_enabled = true;
  runtime_model.StoreResolvedState(state);

  IOSTouchResolvedState loaded = runtime_model.LoadResolvedState();
  REQUIRE(loaded.packet_number == 7);
  REQUIRE(loaded.buttons == (X_INPUT_GAMEPAD_A | X_INPUT_GAMEPAD_B));
  REQUIRE(loaded.left_trigger == 31);
  REQUIRE(loaded.right_trigger == 255);
  REQUIRE(loaded.thumb_lx == -1234);
  REQUIRE(loaded.thumb_ly == 5678);
  REQUIRE(loaded.gameplay_enabled);

  runtime_model.ResetResolvedState();
  loaded = runtime_model.LoadResolvedState();
  REQUIRE(loaded.packet_number == 0);
  REQUIRE(loaded.buttons == 0);
  REQUIRE_FALSE(loaded.gameplay_enabled);
}

TEST_CASE("Touch layout editor adds and duplicates action buttons") {
  IOSTouchLayoutModel layout = CreateDefaultIOSFPSLayoutModel();
  const size_t initial_count = layout.controls.size();

  std::string added_identifier;
  REQUIRE(AddSuggestedActionButtonToIOSTouchLayout(&layout, true,
                                                   &added_identifier));
  REQUIRE(layout.controls.size() == initial_count + 1);
  REQUIRE_FALSE(added_identifier.empty());
  const IOSTouchControlDefinition& added = layout.controls.back();
  REQUIRE(added.identifier == added_identifier);
  REQUIRE(added.type == IOSTouchControlType::kActionButton);
  REQUIRE(added.action == IOSTouchAction::kButtonB);
  REQUIRE(added.has_portrait_frame);
  REQUIRE(added.portrait_normalized_frame.x ==
          Approx(added.normalized_frame.x));
  const IOSTouchAction added_action = added.action;
  const float added_portrait_x = added.portrait_normalized_frame.x;

  std::string duplicate_identifier;
  REQUIRE(DuplicateIOSTouchLayoutActionButton(
      &layout, layout.controls.size() - 1, true, &duplicate_identifier));
  REQUIRE(layout.controls.size() == initial_count + 2);
  const IOSTouchControlDefinition& duplicate = layout.controls.back();
  REQUIRE(duplicate.identifier == duplicate_identifier);
  REQUIRE(duplicate_identifier != added_identifier);
  REQUIRE(duplicate.action == added_action);
  REQUIRE(duplicate.portrait_normalized_frame.x ==
          Approx(std::min(added_portrait_x + 0.03f,
                          1.0f - duplicate.portrait_normalized_frame.width)));
}

TEST_CASE("Touch layout editor mirrors copies and deletes controls") {
  IOSTouchLayoutModel layout = CreateDefaultIOSFPSLayoutModel();
  REQUIRE(layout.controls.size() > 1);
  IOSTouchControlDefinition& control = layout.controls.front();
  control.normalized_frame = IOSTouchRect{0.10f, 0.20f, 0.30f, 0.40f};

  REQUIRE(MirrorIOSTouchLayoutControlHorizontally(&layout, 0, false));
  REQUIRE(layout.controls.front().normalized_frame.x == Approx(0.60f));

  REQUIRE(CopyIOSTouchLayoutFramesAcrossOrientations(&layout, true));
  REQUIRE(layout.controls.front().has_portrait_frame);
  REQUIRE(layout.controls.front().portrait_normalized_frame.x == Approx(0.60f));

  REQUIRE(CopyIOSTouchLayoutFramesAcrossOrientations(&layout, false));
  REQUIRE(layout.controls.front().normalized_frame.x == Approx(0.60f));

  const size_t before_delete_count = layout.controls.size();
  REQUIRE(DeleteIOSTouchLayoutControl(&layout, 0));
  REQUIRE(layout.controls.size() == before_delete_count - 1);

  IOSTouchLayoutModel single_control_layout;
  single_control_layout.controls.push_back(IOSTouchControlDefinition{});
  REQUIRE_FALSE(DeleteIOSTouchLayoutControl(&single_control_layout, 0));
  REQUIRE(single_control_layout.controls.size() == 1);
}

}  // namespace xe::hid::touch::test
