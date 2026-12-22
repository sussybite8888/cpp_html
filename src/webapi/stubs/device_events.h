// DeviceOrientationEvent (Device Orientation §4.1) and DeviceMotionEvent (Device Orientation §4.2): real Events with
// the sensor members that a sensorless device reports as null (Chrome 159 headless). Created through createEvent
// (DOM §4.5) after registerDeviceEventInterfaces(). Owner: webapi-device-stubs.
#pragma once

#include <optional>

#include "dom/event.h"
#include "webapi/webapi_types.h"

namespace web::webapi {

class DeviceOrientationEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO();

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

// DeviceMotionEventAcceleration (Device Orientation §4.2.1): every axis may be null.
class DeviceMotionEventAcceleration final : public RefCounted<DeviceMotionEventAcceleration>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  DeviceMotionEventAcceleration(std::optional<double> x, std::optional<double> y, std::optional<double> z)
      : x_(x), y_(y), z_(z) {}
  std::optional<double> x() const { return x_; }
  std::optional<double> y() const { return y_; }
  std::optional<double> z() const { return z_; }

 private:
  std::optional<double> x_, y_, z_;
};

// DeviceMotionEventRotationRate (Device Orientation §4.2.2): every axis may be null.
class DeviceMotionEventRotationRate final : public RefCounted<DeviceMotionEventRotationRate>, public ScriptWrappable {
  DEFINE_WRAPPERTYPEINFO();

 public:
  DeviceMotionEventRotationRate(std::optional<double> alpha, std::optional<double> beta, std::optional<double> gamma)
      : alpha_(alpha), beta_(beta), gamma_(gamma) {}
  std::optional<double> alpha() const { return alpha_; }
  std::optional<double> beta() const { return beta_; }
  std::optional<double> gamma() const { return gamma_; }

 private:
  std::optional<double> alpha_, beta_, gamma_;
};

class DeviceMotionEvent final : public dom::Event {
  DEFINE_WRAPPERTYPEINFO();

 public:
  struct Init : dom::EventInit {
    RefPtr<DeviceMotionEventAcceleration> acceleration, accelerationIncludingGravity;
    RefPtr<DeviceMotionEventRotationRate> rotationRate;
    std::optional<double> interval;
  };
  DeviceMotionEvent(const AtomicString& type, const Init& init);
  explicit DeviceMotionEvent(const AtomicString& type) : DeviceMotionEvent(type, Init{}) {}
  // Nullable interface members: a sensorless device reports null, so these are always null for created events.
  RefPtr<DeviceMotionEventAcceleration> acceleration() const { return acceleration_; }
  RefPtr<DeviceMotionEventAcceleration> accelerationIncludingGravity() const { return accelerationIncludingGravity_; }
  RefPtr<DeviceMotionEventRotationRate> rotationRate() const { return rotationRate_; }
  std::optional<double> interval() const { return interval_; }
  const char* interfaceName() const override { return "DeviceMotionEvent"; }

 private:
  RefPtr<DeviceMotionEventAcceleration> acceleration_, accelerationIncludingGravity_;
  RefPtr<DeviceMotionEventRotationRate> rotationRate_;
  std::optional<double> interval_;
};

}  // namespace web::webapi
