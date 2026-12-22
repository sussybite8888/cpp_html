// DeviceOrientationEvent (Device Orientation §4.1) and DeviceMotionEvent (Device Orientation §4.2): real Events with
// the sensor members that a sensorless device reports as null (Chrome 157 headless). Created through createEvent
// (DOM §4.5) after registerDeviceEventInterfaces(). Owner: webapi-device-stubs.
#pragma once

#include <optional>

#include "dom/event.h"

namespace web::webapi {

class DeviceOrientationEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO_AS(Event);

 public:
  // DeviceOrientationEventInit: a null member is reported as null.
  struct Init : dom::EventInit {
    std::optional<double> alpha, beta, gamma;
    bool absolute = false;
  };
  DeviceOrientationEvent(const AtomicString& type, const Init& init);
  explicit DeviceOrientationEvent(const AtomicString& type) : DeviceOrientationEvent(type, Init{}) {}
  std::optional<double> alpha() const { return alpha_; }
  std::optional<double> beta() const { return beta_; }
  std::optional<double> gamma() const { return gamma_; }
  bool absolute() const { return absolute_; }
  const char* interfaceName() const override { return "DeviceOrientationEvent"; }

 private:
  std::optional<double> alpha_, beta_, gamma_;
  bool absolute_ = false;
};

class DeviceMotionEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO_AS(Event);

 public:
  // A three-axis reading (DeviceMotionEventAcceleration / DeviceMotionEventRotationRate); every axis may be null.
  struct Vector {
    std::optional<double> x, y, z;
  };
  struct Init : dom::EventInit {
    Vector acceleration, accelerationIncludingGravity, rotationRate;
    std::optional<double> interval;
  };
  DeviceMotionEvent(const AtomicString& type, const Init& init);
  explicit DeviceMotionEvent(const AtomicString& type) : DeviceMotionEvent(type, Init{}) {}
  const Vector& acceleration() const { return acceleration_; }
  const Vector& accelerationIncludingGravity() const { return accelerationIncludingGravity_; }
  const Vector& rotationRate() const { return rotationRate_; }
  std::optional<double> interval() const { return interval_; }
  const char* interfaceName() const override { return "DeviceMotionEvent"; }

 private:
  Vector acceleration_, accelerationIncludingGravity_, rotationRate_;
  std::optional<double> interval_;
};

}  // namespace web::webapi
