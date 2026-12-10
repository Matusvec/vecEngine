#pragma once
#include "game/flight_controller.h"  // FlightInput, readFlightInput
#include "physics/aero.h"

#include <glm/glm.hpp>

class Camera;
class Input;

// Rigid-body flight model (aero::step) behind the same public surface FlightController gives
// BLACKBOX: position, velocity, yaw/pitch/roll in degrees, throttle, the aileron actuator lag,
// onGround(), speed(), forward(), reset(), freeze(), the chase/cockpit camera.
//
// `body` is the source of truth. position, velocity, yaw, pitch and roll are copies of it,
// refreshed by step() and reset(); writing them moves nothing. To place the aircraft call
// reset(), or edit `body` directly.
//
// Euler convention (aero::orientationFromEuler / eulerFromOrientation; matches FlightController::forward()
// and plane_model.cpp orientPlane):
//   body -> world = Ry(-yaw) * Rz(pitch) * Rx(roll), standard right-handed rotations,
//   body +X nose, +Y up, +Z right wing. yaw -90 faces -Z; + pitch = nose up; + roll = right wing down.
class AeroFlight {
public:
	// groundHeight is the world Y of the flat surface (BLACKBOX: GROUND), not the resting CG altitude.
	AeroFlight(Camera& camera, const glm::vec3& startPos, float groundHeight = -1.0e9f);

	// Reads GLFW keys/mouse and advances one step. Defined in flight_input.cpp.
	void update(float dt, const Input& input);
	// Advances physics one step from decoded input. If frozen, no-op.
	void step(float dt, const FlightInput& in);

	void freeze()   { frozen = true; }
	void unfreeze() { frozen = false; }
	bool isFrozen() const { return frozen; }
	bool onGround() const { return lastReport.onGround; }

	// At rest at spawnPos (the CG), heading -Z, wings level, engine off, actuator centred.
	// Does NOT toggle frozen; caller decides.
	void reset(const glm::vec3& spawnPos);

	void toggleView() { thirdPerson = !thirdPerson; }
	bool isThirdPerson() const { return thirdPerson; }

	float speed() const;     // |velocity|, ground speed (lastReport.airspeed is airspeed)
	glm::vec3 forward() const;
	// Height of the lowest gear contact point above groundHeight, >= 0 (CG height with no gear).
	float altitudeAGL() const;
	// Airborne with a lifting surface (wing or tailplane) past its stall break.
	bool stalled() const;

	aero::AircraftDef aircraft = aero::AircraftDef::trainer();  // call reset() after replacing it
	aero::BodyState body;
	aero::ForceReport lastReport;
	float groundHeight;

	// Read-only copies of `body`, in FlightController's units.
	glm::vec3 position;      // CG, world
	glm::vec3 velocity{0.0f};
	float yaw   = -90.0f;    // degrees
	float pitch = 0.0f;
	float roll  = 0.0f;

	float throttle = 0.0f;   // [0..1], W/S and number row exactly like FlightController

	// Last-frame raw key inputs in [-1, 1], for the plane model's control-surface animation.
	float pitchInput = 0.0f;
	float rollInput  = 0.0f;
	// What the aero model actually received last step.
	float elevatorInput = 0.0f;  // pitch keys through the slew limiter
	float yawInput   = 0.0f;     // rudder through the slew limiter, includes ground steering from the roll keys
	float brakeInput = 0.0f;     // brake, includes the idle auto-brake

	// Keys are bang-bang; a rigid body would slam full elevator on a tap and stall. Elevator and rudder
	// move toward the key target at controlSlewRate (full travel per second) and return to centre at
	// controlReturnRate. The aileron is NOT slewed: its actuator lag below is telemetry-critical.
	float controlSlewRate = 2.5f;
	float controlReturnRate = 4.0f;

	// BLACKBOX: left aileron actuator, identical to FlightController. The aero model receives the
	// MEASURED deflection (aileronMeasDeg / maxAileronDeg), which chases the command with a first-order lag.
	float aileronCmdDeg = 0.0f;
	float aileronMeasDeg = 0.0f;
	float maxAileronDeg = 20.0f;
	float aileronTau = 0.05f;

	// On the ground below this throttle the wheel brakes come on by themselves, so idle stops the aircraft.
	// SPACE's 0.05 idle creep sits exactly at the threshold and still rolls.
	float autoBrakeThrottle = 0.05f;

private:
	void syncFromBody();
	void syncCamera();
	aero::Environment environment() const;
	Camera& camera;
	bool frozen = false;
	bool thirdPerson = false;
};
