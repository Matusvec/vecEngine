#include "game/aero_flight.h"

#include "renderer/camera.h"

#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>

namespace {
const glm::vec3 AXIS_X{1.0f, 0.0f, 0.0f};  // body nose

// Moves current toward target, at returnRate while that shrinks |current| (back toward centre),
// otherwise at rate. Never overshoots the target.
float slew(float current, float target, float rate, float returnRate, float dt) {
	float delta = target - current;
	bool towardCentre = current != 0.0f && (delta > 0.0f) != (current > 0.0f);
	float maxStep = (towardCentre ? returnRate : rate) * std::max(dt, 0.0f);
	return current + std::clamp(delta, -maxStep, maxStep);
}
}  // namespace

AeroFlight::AeroFlight(Camera& camera, const glm::vec3& startPos, float groundHeight)
	: groundHeight(groundHeight), camera(camera) {
	reset(startPos);
}

aero::Environment AeroFlight::environment() const {
	aero::Environment env;
	env.groundHeight = groundHeight;
	return env;
}

void AeroFlight::reset(const glm::vec3& spawnPos) {
	body = aero::BodyState{};
	body.position = spawnPos;
	body.orientation = aero::orientationFromEuler(-90.0f, 0.0f, 0.0f);
	throttle = 0.0f;
	pitchInput = rollInput = elevatorInput = yawInput = brakeInput = rollCommand = 0.0f;
	aileronCmdDeg = aileronMeasDeg = 0.0f;
	// Evaluate once without moving, so onGround() and the report describe the spawn before the first step.
	lastReport = aero::computeForces(aircraft, body, aero::Controls{}, environment());
	syncFromBody();
	syncCamera();
}

void AeroFlight::syncFromBody() {
	position = body.position;
	velocity = body.velocity;
	glm::vec3 e = aero::eulerFromOrientation(body.orientation, yaw);
	yaw = e.x;
	pitch = e.y;
	roll = e.z;
}

void AeroFlight::syncCamera() {
	if (thirdPerson) {
		// Chase camera: 14 units behind, 4 above, horizon kept level (same as FlightController).
		glm::vec3 fwd = forward();
		camera.position = position - fwd * 14.0f + glm::vec3(0.0f, 4.0f, 0.0f);
		camera.yaw = yaw;
		camera.pitch = pitch;
		camera.roll = 0.0f;
	} else {
		camera.position = position;
		camera.yaw = yaw;
		camera.pitch = pitch;
		camera.roll = roll;
	}
	camera.updateVectors();
}

float AeroFlight::speed() const {
	return glm::length(velocity);
}

glm::vec3 AeroFlight::forward() const {
	return glm::normalize(body.orientation * AXIS_X);
}

float AeroFlight::altitudeAGL() const {
	if (aircraft.gear.empty()) return std::max(0.0f, body.position.y - groundHeight);
	float lowest = 1e30f;
	for (const aero::GearLeg& leg : aircraft.gear)
		lowest = std::min(lowest, (body.position + body.orientation * leg.position).y);
	return std::max(0.0f, lowest - groundHeight);
}

// d(roll)/dt of the Euler roll angle, from the body rates. Body x = roll rate (+ right wing down),
// y = yaw rate (+ nose left), z = pitch rate (+ nose up); in standard x-fwd/y-right/z-down terms
// p = wx, q = wz, r = -wy, and phi' = p + tan(theta) (q sin(phi) + r cos(phi)).
float AeroFlight::eulerRollRateDeg() const {
	const glm::vec3& w = body.angularVelocity;
	float phi = glm::radians(roll), theta = glm::radians(std::clamp(pitch, -80.0f, 80.0f));
	return glm::degrees(w.x + std::tan(theta) * (w.z * std::sin(phi) - w.y * std::cos(phi)));
}

float AeroFlight::protectBank(float pilotRoll, bool ground) const {
	const float bank = std::fabs(roll);
	if (ground || bankLimitDeg <= 0.0f || bank < bankLimitDeg - bankFadeDeg || bank >= 90.0f
	    || std::fabs(pitch) >= bankPitchGateDeg) return pilotRoll;
	const float side = roll >= 0.0f ? 1.0f : -1.0f;  // a command times side > 0 increases |bank|
	const float predicted = bank + side * eulerRollRateDeg() * bankLeadSec;
	float outward = pilotRoll * side;
	if (outward > 0.0f) outward *= std::clamp((bankLimitDeg - predicted) / std::max(bankFadeDeg, 1e-3f), 0.0f, 1.0f);
	if (predicted > bankLimitDeg) outward -= bankRestoreGain * (predicted - bankLimitDeg);
	// outward only ever moves toward wings-level, so a pilot's roll-out is never weakened (|key| <= 1).
	return std::clamp(outward * side, -1.0f, 1.0f);
}

bool AeroFlight::stalled() const {
	if (lastReport.onGround) return false;  // taxiing at a few m/s gives meaningless angles of attack
	size_t n = std::min(aircraft.surfaces.size(), lastReport.surfaces.size());
	for (size_t i = 0; i < n; ++i)
		if (std::fabs(aircraft.surfaces[i].normal.y) > 0.5f && lastReport.surfaces[i].stalled) return true;
	return false;
}

void AeroFlight::step(float dt, const FlightInput& in) {
	if (frozen) return;
	const bool ground = onGround();

	// Throttle: identical to FlightController (W/S ramp, shift burn, number-row presets).
	throttle += in.throttleAxis * dt * 0.55f;
	if (in.throttlePreset >= 0) throttle = (float)in.throttlePreset / 8.0f;  // 1 = idle, 9 = max
	throttle = std::clamp(throttle, 0.0f, 1.0f);

	pitchInput = in.pitchAxis;
	rollInput = in.rollAxis;

	// Bank-angle protection shapes the key; the actuator lag below then runs on the shaped command unchanged.
	rollCommand = protectBank(in.rollAxis, ground);

	// BLACKBOX actuator lag, the exact form FlightController uses (the bridge's estimator assumes it).
	aileronCmdDeg = rollCommand * maxAileronDeg;
	aileronMeasDeg += (aileronCmdDeg - aileronMeasDeg) * (1.0f - std::exp(-dt / std::max(aileronTau, 1e-3f)));

	elevatorInput = slew(elevatorInput, std::clamp(in.pitchAxis, -1.0f, 1.0f), controlSlewRate, controlReturnRate, dt);
	// On the wheels the roll keys also steer the nosewheel, as they did with the arcade model.
	float rudderTarget = std::clamp(in.yawAxis + (ground ? in.rollAxis : 0.0f), -1.0f, 1.0f);
	yawInput = slew(yawInput, rudderTarget, controlSlewRate, controlReturnRate, dt);
	float autoBrake = (ground && throttle < autoBrakeThrottle) ? 1.0f : 0.0f;
	brakeInput = std::max(std::clamp(in.brake, 0.0f, 1.0f), autoBrake);

	aero::Controls controls;
	controls.throttle = throttle;
	controls.aileron = std::clamp(aileronMeasDeg / maxAileronDeg, -1.0f, 1.0f);
	controls.elevator = elevatorInput;
	controls.rudder = yawInput;
	controls.brake = brakeInput;

	// aero::step substeps internally; cap a long hitch (window drag, breakpoint) at its 0.25 s guarantee.
	lastReport = aero::step(aircraft, body, controls, environment(), std::clamp(dt, 0.0f, 0.25f));
	syncFromBody();
	syncCamera();
}
