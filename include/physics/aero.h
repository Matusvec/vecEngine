#pragma once
// Rigid-body aerodynamics (docs/ENGINE_BACKLOG.md §Aerodynamics). Pure math: no GL, no GLFW,
// no Camera, so flight_tests and the headless wind tunnel link it directly.
//
// CONTRACT between physicist (owns this header + src/aero.cpp), builder (AeroFlight adapter,
// wind tunnel app) and tester (tests/). Change a signature only after telling the other two.
//
// Units: SI throughout (m, kg, s, N, rad internally; *Deg fields are degrees).
//
// Frames
//   World: +Y up. Engine convention: forward(yaw, pitch) = (cos yaw cos pitch, sin pitch, sin yaw cos pitch),
//          so yaw -90 faces -Z.
//   Body:  origin at the CG. +X nose, +Y up through the canopy, +Z right wingtip.
//          Identity orientation = nose along world +X, wings level (yaw 0, pitch 0, roll 0).
//   Body angular velocity (right-handed): x = roll rate (+ right wing down),
//          y = yaw rate (+ nose LEFT), z = pitch rate (+ nose up).

#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

#include <string>
#include <vector>

namespace aero {

// Engine Euler angles (degrees) <-> body orientation (body -> world quaternion).
//   orientation = angleAxis(-yaw, Y) * angleAxis(pitch, Z) * angleAxis(roll, X); + roll = right wing down.
// eulerFromOrientation returns (yaw, pitch, roll). With the nose exactly vertical, yaw and roll share
// an axis: it keeps previousYawDeg and puts the rest into roll.
glm::quat orientationFromEuler(float yawDeg, float pitchDeg, float rollDeg);
glm::vec3 eulerFromOrientation(const glm::quat& q, float previousYawDeg = 0.0f);

// Lift/drag coefficient curves of one surface: linear lift up to +-alphaStallDeg, then a continuous
// (C0) blend over a few degrees into flat-plate behaviour (Cl = sin 2a, Cd = cd0 + 1.9 sin^2 a),
// which covers the full +-180 deg range. Cl peaks at the stall, with a corner there. alpha in radians, the surface's local angle of attack
// (free-stream angle + incidence + control deflection).
struct Airfoil {
	float cl0 = 0.0f;             // Cl at alpha = 0
	float clAlpha = 5.0f;         // dCl/dalpha in the linear region, per rad (finite-wing slope)
	float alphaStallDeg = 15.0f;  // end of the linear region; Cl peaks here
	float cd0 = 0.02f;            // parasite drag
	float inducedK = 0.05f;       // Cd = cd0 + inducedK * Cl^2 below stall
	float cl(float alphaRad) const;
	float cd(float alphaRad) const;
};

enum class Control { None, AileronLeft, AileronRight, Elevator, Rudder };

struct Surface {
	std::string name;
	glm::vec3 position{0.0f};      // aerodynamic centre relative to the CG, body frame (m)
	glm::vec3 normal{0, 1, 0};     // lift direction at zero incidence, body frame (+Y wings/tail, +Z fin)
	float area = 1.0f;             // m^2
	float incidenceDeg = 0.0f;     // fixed rigging angle
	Airfoil foil;
	Control control = Control::None;
	float maxDeflectionDeg = 0.0f; // incidence change at full control input. The sign comes from the
	                               // geometry: + input always gives the moment the Controls comment names.
	bool mainWing = false;         // counts toward referenceArea() (and the mean chord = area / wingSpan)
};

// One ground contact point: wheel or skid (wingtips and tail get skids so nothing clips the surface).
struct GearLeg {
	std::string name;
	glm::vec3 position{0.0f};      // contact point, uncompressed, body frame (m)
	float stiffness = 0.0f;        // N/m
	float damping = 0.0f;          // N s/m
	float rollingFriction = 0.02f; // along the wheel
	float brakingFriction = 0.6f;  // along the wheel at brake = 1
	float lateralFriction = 0.8f;  // across the wheel (skids: same as rolling)
	bool steers = false;           // nosewheel: rudder input turns it
};

struct AircraftDef {
	std::string name;
	float mass = 1000.0f;            // kg
	glm::vec3 inertia{1000.0f};      // principal moments about body x (roll), y (yaw), z (pitch), kg m^2
	float maxThrust = 0.0f;          // N at zero airspeed, sea level, full throttle
	float propZeroThrustSpeed = 0.0f;// m/s where prop thrust has fallen to zero
	float maxSteerDeg = 30.0f;       // nosewheel angle at full rudder
	float wingSpan = 10.0f;          // m, tip to tip of the mainWing surfaces (reference span)
	std::vector<Surface> surfaces;
	std::vector<GearLeg> gear;

	// The BLACKBOX aircraft. Targets in the CONTRACT TARGETS block below.
	static AircraftDef trainer();
};

struct Controls {
	float throttle = 0.0f;  // 0..1
	float aileron = 0.0f;   // -1..1, + = roll right. Already lagged by the caller's actuator model.
	float elevator = 0.0f;  // -1..1, + = nose up (pull)
	float rudder = 0.0f;    // -1..1, + = nose right; also steers the nosewheel
	float brake = 0.0f;     // 0..1
};

struct BodyState {
	glm::vec3 position{0.0f};          // CG, world (m)
	glm::vec3 velocity{0.0f};          // CG, world (m/s)
	glm::quat orientation{1, 0, 0, 0}; // body -> world
	glm::vec3 angularVelocity{0.0f};   // body frame (rad/s)
};

struct Environment {
	float groundHeight = -1.0e9f;  // world Y of the flat surface under the aircraft
	glm::vec3 wind{0.0f};          // world (m/s)
};

struct SurfaceForce {
	glm::vec3 lift{0.0f}, drag{0.0f};  // world (N)
	float alphaDeg = 0.0f;
	bool stalled = false;
};

// Everything one evaluation produced. Telemetry, tests and the tunnel read this.
struct ForceReport {
	glm::vec3 force{0.0f};   // total on the CG, world (N), gravity included
	glm::vec3 torque{0.0f};  // total about the CG, body (N m)
	glm::vec3 lift{0.0f}, drag{0.0f}, thrust{0.0f}, gravity{0.0f}, gear{0.0f};  // world (N)
	std::vector<SurfaceForce> surfaces;  // same order as AircraftDef::surfaces
	bool onGround = false;   // any gear leg in contact
	float airspeed = 0.0f;   // m/s, relative to the air
	float alphaDeg = 0.0f;   // whole-aircraft angle of attack (body x vs airflow, in the x-y plane)
	float betaDeg = 0.0f;    // sideslip
	float rho = 1.225f;      // air density used (kg/m^3)
};

// ISA troposphere, altitude = world Y in metres (treated as MSL). 1.225 at 0, ~0.364 at 11000.
float airDensity(float altitudeM);

// Forces and moments at one instant. Does not change the state.
ForceReport computeForces(const AircraftDef& def, const BodyState& s, const Controls& c, const Environment& env);

// Advances by dt with internal fixed substeps (1/240 s or finer), semi-implicit Euler.
// Stable for any dt the render loop produces (frame hitches up to 0.25 s); a longer dt is clamped to
// 0.25 s, dt <= 0 only evaluates. Returns the last substep's report.
ForceReport step(const AircraftDef& def, BodyState& s, const Controls& c, const Environment& env, float dt);

// Wind tunnel: aircraft held fixed, free stream at (alpha, beta, airspeed), density rho.
// Coefficients use referenceArea() and the mean wing chord; Cm about the CG, + = nose up.
struct Coefficients {
	float CL = 0.0f, CD = 0.0f, Cm = 0.0f;
	float lift = 0.0f, drag = 0.0f, pitchMoment = 0.0f;  // N, N, N m
};
Coefficients tunnel(const AircraftDef& def, float alphaDeg, float betaDeg, float airspeed, float rho,
                    const Controls& c = {});
float referenceArea(const AircraftDef& def);  // main wing area, m^2

// Steady, wings-level, unaccelerated flight at this airspeed and altitude.
struct Trim {
	bool ok = false;
	float alphaDeg = 0.0f;
	float elevator = 0.0f;  // -1..1
	float throttle = 0.0f;  // 0..1; ok = false if more than full throttle would be needed
};
Trim trimLevel(const AircraftDef& def, float airspeed, float altitudeM);

// Body state for that trim: level, heading along world forward(yawDeg, 0), at position.
BodyState trimmedState(const AircraftDef& def, const Trim& t, float airspeed, const glm::vec3& position, float yawDeg);

// CONTRACT TARGETS for AircraftDef::trainer() (tester asserts these; physicist tunes to them).
// They match today's BLACKBOX tuning (apps/blackbox_main.cpp) so the app keeps its feel.
//   Static rest: CG settles 1.2 m (+-0.1) above the ground, inside 3 s, then |vy| < 0.01.
//   Clean 1 g stall at sea level: 38..45 m/s.
//   Takeoff, full throttle from rest, elevator +1 once airspeed > 40 m/s: airborne < 30 s and < 1000 m.
//   Max level speed, full throttle, sea level: 120..160 m/s.
//   Full aileron at 80 m/s: roll rate 50..120 deg/s.
//   Static stability: tunnel Cm decreases with alpha over -4..10 deg.
//   Max L/D: 8..16.
//   Idle + brake 1 on the ground from 30 m/s: stops inside 15 s.
//   Trim at 80 m/s, 500 m: ok, and holding the trimmed controls for 60 s keeps altitude within 30 m.
// Handling (from leader: flown on a keyboard, replaces an auto-levelling arcade model):
//   Hands-off rigging: the elevator-0 trim speed at cruise throttle is 70..85 m/s.
//   Spiral stability: from a 15 deg bank at 80 m/s, hands-off at trim throttle, |bank| < 10 deg after
//   30 s and never above the starting 15 deg.
//   Full elevator at 80 m/s (sea level, from trim) peaks at or under 4.5 g (CLmax-limited below Va ≈ 86 m/s).

}  // namespace aero
