// Rigid-body aerodynamics. See include/physics/aero.h for frames, units and the contract.
//
// Per surface each evaluation: the surface's motion through the air (CG velocity minus wind, plus
// omega x r), with the spanwise part removed, gives a local angle of attack and dynamic pressure;
// lift is perpendicular to that flow, drag along it, both applied at the surface so they also make
// the pitching, rolling and yawing moments (and the damping: omega x r changes the local alpha).
// Ground contact is a spring/damper per gear leg or skid with friction, plus a hard floor.
#include "physics/aero.h"

#include <algorithm>
#include <cmath>

namespace aero {

namespace {

constexpr float PI = 3.14159265358979f;
constexpr float GRAVITY = 9.80665f;
constexpr float SUBSTEP = 1.0f / 240.0f;
constexpr float MAX_DT = 0.25f;
constexpr float STALL_BLEND_DEG = 6.0f;  // linear lift blends into flat plate over this many degrees past stall
constexpr float MIN_FLOW = 0.5f;         // m/s: slower than this a surface is in still air, alpha undefined, no force
constexpr float FRICTION_SLIP = 0.2f;    // m/s: contact friction ramps to its full value over this much slip (or more under heavy load, see the gear loop)
constexpr float HARD_TRAVEL = 0.25f;     // m: no contact point may sink further than this below the surface
constexpr float CG_FLOOR = 0.45f;        // m: fuselage half-height; the CG never goes nearer the surface

const glm::vec3 AXIS_X(1.0f, 0.0f, 0.0f), AXIS_Y(0.0f, 1.0f, 0.0f), AXIS_Z(0.0f, 0.0f, 1.0f);

float smoothstep(float edge0, float edge1, float x) {
	float t = std::clamp((x - edge0) / (edge1 - edge0), 0.0f, 1.0f);
	return t * t * (3.0f - 2.0f * t);
}

float wrapPi(float a) {
	return std::remainder(a, 2.0f * PI);  // (-pi, pi]
}

float saturate(float x) { return std::clamp(x, -1.0f, 1.0f); }

bool finite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }

bool finite(const BodyState& s) {
	return finite(s.position) && finite(s.velocity) && finite(s.angularVelocity) &&
	       std::isfinite(s.orientation.w) && std::isfinite(s.orientation.x) &&
	       std::isfinite(s.orientation.y) && std::isfinite(s.orientation.z);
}

Controls clamped(const Controls& c) {
	Controls out;
	out.throttle = std::isfinite(c.throttle) ? std::clamp(c.throttle, 0.0f, 1.0f) : 0.0f;
	out.aileron  = std::isfinite(c.aileron)  ? saturate(c.aileron)  : 0.0f;
	out.elevator = std::isfinite(c.elevator) ? saturate(c.elevator) : 0.0f;
	out.rudder   = std::isfinite(c.rudder)   ? saturate(c.rudder)   : 0.0f;
	out.brake    = std::isfinite(c.brake)    ? std::clamp(c.brake, 0.0f, 1.0f) : 0.0f;
	return out;
}

float controlInput(const Controls& c, Control k) {
	switch (k) {
	case Control::AileronLeft:
	case Control::AileronRight: return c.aileron;
	case Control::Elevator:     return c.elevator;
	case Control::Rudder:       return c.rudder;
	case Control::None:         break;
	}
	return 0.0f;
}

// + input must give the moment Controls documents: + aileron rolls right (+x), + elevator pitches the
// nose up (+z), + rudder yaws the nose right (-y). Which way the incidence has to change for that
// follows from where the surface sits: its moment per unit lift is position x normal.
float controlSign(const Surface& s) {
	glm::vec3 m = glm::cross(s.position, s.normal);
	switch (s.control) {
	case Control::AileronLeft:
	case Control::AileronRight: return m.x >= 0.0f ? 1.0f : -1.0f;
	case Control::Elevator:     return m.z >= 0.0f ? 1.0f : -1.0f;
	case Control::Rudder:       return m.y <= 0.0f ? 1.0f : -1.0f;
	case Control::None:         break;
	}
	return 0.0f;
}

// The whole evaluation, density given (the tunnel and the trim solver pick their own), controls NOT
// clamped (the trim solver needs a smooth residual past the stops; public entry points clamp first).
ForceReport evaluate(const AircraftDef& def, const BodyState& s, const Controls& c, const Environment& env,
                     float rho, bool withGravity) {
	ForceReport r;
	r.rho = rho;
	r.surfaces.resize(def.surfaces.size());

	const glm::mat3 R = glm::mat3_cast(glm::normalize(s.orientation));  // body -> world
	const glm::mat3 Rt = glm::transpose(R);
	const glm::vec3 airVel = Rt * (s.velocity - env.wind);  // the CG's motion through the air, body
	const float V = glm::length(airVel);
	r.airspeed = V;
	if (V > MIN_FLOW) {
		r.alphaDeg = glm::degrees(std::atan2(-airVel.y, airVel.x));
		r.betaDeg = glm::degrees(std::asin(saturate(airVel.z / V)));
	}

	glm::vec3 torque(0.0f);  // body
	glm::vec3 lift(0.0f), drag(0.0f);  // body

	for (size_t i = 0; i < def.surfaces.size(); ++i) {
		const Surface& sf = def.surfaces[i];
		SurfaceForce& out = r.surfaces[i];

		float nLen = glm::length(sf.normal);
		glm::vec3 n = nLen > 1e-6f ? sf.normal / nLen : AXIS_Y;
		glm::vec3 chord = AXIS_X - glm::dot(AXIS_X, n) * n;  // chord line lies along the fuselage
		float cLen = glm::length(chord);
		if (cLen < 1e-4f) continue;  // a surface facing the nose has no defined chord
		chord /= cLen;
		const glm::vec3 span = glm::cross(chord, n);

		glm::vec3 u = airVel + glm::cross(s.angularVelocity, sf.position);  // surface through the air
		u -= glm::dot(u, span) * span;  // spanwise flow makes no lift
		float Vp = glm::length(u);

		float deflectionDeg = sf.maxDeflectionDeg * controlSign(sf) * controlInput(c, sf.control);
		float flowAlpha = Vp > MIN_FLOW ? std::atan2(-glm::dot(u, n), glm::dot(u, chord)) : 0.0f;
		float alpha = wrapPi(flowAlpha + glm::radians(sf.incidenceDeg + deflectionDeg));
		out.alphaDeg = glm::degrees(alpha);
		out.stalled = std::fabs(alpha) > glm::radians(sf.foil.alphaStallDeg);
		if (Vp <= MIN_FLOW) continue;

		glm::vec3 flowDir = u / Vp;
		glm::vec3 liftDir = glm::cross(span, flowDir);  // unit: span is perpendicular to flowDir
		float qS = 0.5f * rho * Vp * Vp * sf.area;
		glm::vec3 L = liftDir * (qS * sf.foil.cl(alpha));
		glm::vec3 D = -flowDir * (qS * sf.foil.cd(alpha));
		lift += L;
		drag += D;
		torque += glm::cross(sf.position, L + D);
		out.lift = R * L;
		out.drag = R * D;
	}

	// Thrust along the body axis through the CG, falling off linearly with forward airspeed.
	float falloff = def.propZeroThrustSpeed > 0.0f
		? std::clamp(1.0f - airVel.x / def.propZeroThrustSpeed, 0.0f, 1.0f) : 1.0f;
	float thrust = c.throttle * def.maxThrust * falloff * (rho / 1.225f);

	// Gear and skids: spring/damper normal force, rolling/brake friction along the wheel, side friction across.
	glm::vec3 gear(0.0f);  // world
	const glm::vec3 omegaWorld = R * s.angularVelocity;
	const float invMass = 1.0f / std::max(def.mass, 1e-3f);
	const glm::vec3 inertia = glm::max(def.inertia, glm::vec3(1e-3f));
	for (const GearLeg& leg : def.gear) {
		glm::vec3 rW = R * leg.position;
		float depth = env.groundHeight - (s.position.y + rW.y);
		if (depth <= 0.0f) continue;
		r.onGround = true;
		glm::vec3 vp = s.velocity + glm::cross(omegaWorld, rW);
		float N = leg.stiffness * depth - leg.damping * vp.y;
		if (N <= 0.0f) continue;  // the leg extends faster than the surface: no pull

		float steer = leg.steers ? glm::radians(def.maxSteerDeg) * c.rudder : 0.0f;  // + = toward the right wing
		glm::vec3 heading = R * glm::vec3(std::cos(steer), 0.0f, std::sin(steer));
		heading.y = 0.0f;
		float hLen = glm::length(heading);
		heading = hLen > 1e-3f ? heading / hLen : AXIS_X;  // pointing straight up or down: any heading
		glm::vec3 side = glm::cross(AXIS_Y, heading);

		// Below the slip speed the friction ramp is a damper of mu N / slip. An explicit substep overshoots
		// once mu N h / slip times the contact's effective inverse mass passes 1 (a hard touchdown puts
		// ~60 kN on a main leg, and the slip then flips sign every substep), so a heavy load widens the
		// ramp to keep that gain at 1/3. Ordinary loads keep FRICTION_SLIP.
		auto friction = [&](const glm::vec3& dir, float mu) {
			glm::vec3 arm = glm::cross(leg.position, Rt * dir);  // body: moment arm of a force along dir
			float invMeff = invMass + glm::dot(arm, arm / inertia);
			float slip = std::max(FRICTION_SLIP, 3.0f * SUBSTEP * mu * N * invMeff);
			return -dir * (mu * N * saturate(glm::dot(vp, dir) / slip));
		};
		float muLong = leg.rollingFriction + leg.brakingFriction * c.brake;
		glm::vec3 F = AXIS_Y * N + friction(heading, muLong) + friction(side, leg.lateralFriction);
		gear += F;
		torque += glm::cross(leg.position, Rt * F);
	}

	r.lift = R * lift;
	r.drag = R * drag;
	r.thrust = R * (AXIS_X * thrust);
	r.gravity = withGravity ? glm::vec3(0.0f, -def.mass * GRAVITY, 0.0f) : glm::vec3(0.0f);
	r.gear = gear;
	r.force = r.lift + r.drag + r.thrust + r.gravity + r.gear;
	r.torque = torque;
	return r;
}

void integrate(const AircraftDef& def, BodyState& s, const ForceReport& r, float h) {
	const float m = std::max(def.mass, 1e-3f);
	const glm::vec3 I = glm::max(def.inertia, glm::vec3(1e-3f));
	s.velocity += r.force / m * h;
	s.position += s.velocity * h;

	// Rotation: carry angular momentum in the world frame, where dL/dt = torque with no gyroscopic
	// term to integrate, so a torque-free tumble keeps L exactly. (Explicit Euler on the body-frame
	// Euler equations spirals outward: |L| drifted 1.3% and KE grew 2.5% over a 60 s tumble.)
	// Rotate by the midpoint rate: omega recovered from L at the half-rotated attitude.
	const glm::vec3 L = s.orientation * (I * s.angularVelocity) + (s.orientation * r.torque) * h;
	auto omegaAt = [&](const glm::quat& q) { return (glm::inverse(q) * L) / I; };
	auto rotated = [](const glm::quat& q, const glm::vec3& w, float t) {
		float rate = glm::length(w);
		return rate > 1e-9f ? glm::normalize(q * glm::angleAxis(rate * t, w / rate)) : q;
	};
	const glm::quat half = rotated(s.orientation, omegaAt(s.orientation), 0.5f * h);
	s.orientation = glm::normalize(rotated(s.orientation, omegaAt(half), h));
	s.angularVelocity = omegaAt(s.orientation);
}

// Springs alone cannot stop a hard arrival in the travel they have, so nothing goes deeper than
// HARD_TRAVEL and the CG stays a fuselage half-height up; the push kills the downward velocity.
void hardFloor(const AircraftDef& def, BodyState& s, const Environment& env) {
	float excess = env.groundHeight + CG_FLOOR - s.position.y;
	for (const GearLeg& leg : def.gear) {
		float depth = env.groundHeight - (s.position + s.orientation * leg.position).y;
		excess = std::max(excess, depth - HARD_TRAVEL);
	}
	if (excess > 0.0f) {
		s.position.y += excess;
		s.velocity.y = std::max(s.velocity.y, 0.0f);
	}
}

float meanChord(const AircraftDef& def) {
	return referenceArea(def) / std::max(def.wingSpan, 1e-3f);
}

}  // namespace

// ---------------------------------------------------------------------------------------------
glm::quat orientationFromEuler(float yawDeg, float pitchDeg, float rollDeg) {
	return glm::angleAxis(glm::radians(-yawDeg), AXIS_Y)
	     * glm::angleAxis(glm::radians(pitchDeg), AXIS_Z)
	     * glm::angleAxis(glm::radians(rollDeg), AXIS_X);
}

// From builder's AeroFlight version (checked against plane_model.cpp's orientPlane on 200k attitudes).
glm::vec3 eulerFromOrientation(const glm::quat& q, float previousYawDeg) {
	const glm::vec3 nose = q * AXIS_X, up = q * AXIS_Y, right = q * AXIS_Z;
	float horizontal = std::sqrt(nose.x * nose.x + nose.z * nose.z);
	float pitchDeg = glm::degrees(std::atan2(nose.y, horizontal));  // better conditioned than asin near +-90
	if (horizontal > 1e-5f) {
		// Ry(-yaw) leaves Y alone, so the world-Y parts of up and right are cos(p)cos(r) and -cos(p)sin(r).
		return {glm::degrees(std::atan2(nose.z, nose.x)), pitchDeg, glm::degrees(std::atan2(-right.y, up.y))};
	}
	// Nose straight up or down: yaw and roll turn about the same axis. Keep yaw, put the rest in roll.
	float y = glm::radians(previousYawDeg);
	float rx = right.x * std::cos(y) + right.z * std::sin(y);   // Ry(+yaw) * right = Rz(p) Rx(r) * Z
	float rz = -right.x * std::sin(y) + right.z * std::cos(y);  //   = (sin p sin r, -cos p sin r, cos r)
	float sinP = nose.y >= 0.0f ? 1.0f : -1.0f;
	return {previousYawDeg, pitchDeg, glm::degrees(std::atan2(sinP * rx, rz))};
}

// Linear up to stall, then a continuous (C0) blend into a flat plate (Cl = sin 2a): Cl peaks at
// alphaStallDeg, with a corner there (the linear part is clamped), and falls after it. A surface with alphaStallDeg >= 180 never blends (drag-only bodies).
float Airfoil::cl(float alphaRad) const {
	float a = wrapPi(alphaRad);
	float stall = glm::radians(alphaStallDeg);
	float attached = cl0 + clAlpha * std::clamp(a, -stall, stall);
	float t = smoothstep(stall, stall + glm::radians(STALL_BLEND_DEG), std::fabs(a));
	return attached + (std::sin(2.0f * a) - attached) * t;
}

float Airfoil::cd(float alphaRad) const {
	float a = wrapPi(alphaRad);
	float stall = glm::radians(alphaStallDeg);
	float clAttached = cl0 + clAlpha * std::clamp(a, -stall, stall);
	float attached = cd0 + inducedK * clAttached * clAttached;
	float s = std::sin(a);
	float plate = cd0 + 1.9f * s * s;
	float t = smoothstep(stall, stall + glm::radians(STALL_BLEND_DEG), std::fabs(a));
	return attached + (plate - attached) * t;
}

// ISA: troposphere lapse to 11 km, isothermal above.
float airDensity(float altitudeM) {
	if (!std::isfinite(altitudeM)) return 1.225f;
	float h = std::clamp(altitudeM, -2000.0f, 80000.0f);
	if (h <= 11000.0f) {
		float T = 288.15f - 0.0065f * h;
		return 1.225f * std::pow(T / 288.15f, 4.25588f);
	}
	return 0.363918f * std::exp(-(h - 11000.0f) / 6341.62f);
}

ForceReport computeForces(const AircraftDef& def, const BodyState& s, const Controls& c, const Environment& env) {
	return evaluate(def, s, clamped(c), env, airDensity(s.position.y), true);
}

ForceReport step(const AircraftDef& def, BodyState& s, const Controls& c, const Environment& env, float dt) {
	if (!(dt > 0.0f)) return computeForces(def, s, c, env);
	dt = std::min(dt, MAX_DT);
	const int n = std::max(1, (int)std::ceil(dt / SUBSTEP - 1e-4f));
	const float h = dt / (float)n;
	const Controls cc = clamped(c);
	const BodyState start = s;

	ForceReport r;
	for (int i = 0; i < n; ++i) {
		r = evaluate(def, s, cc, env, airDensity(s.position.y), true);
		integrate(def, s, r, h);
		hardFloor(def, s, env);
	}
	if (!finite(s)) {
		// Should not happen; if it does, never hand NaN to the renderer. Freeze where we were.
		s = finite(start) ? start : BodyState{};
		s.velocity = glm::vec3(0.0f);
		s.angularVelocity = glm::vec3(0.0f);
		r = computeForces(def, s, c, env);
	}
	return r;
}

float referenceArea(const AircraftDef& def) {
	float wing = 0.0f, all = 0.0f;
	for (const Surface& s : def.surfaces) {
		all += s.area;
		if (s.mainWing) wing += s.area;
	}
	return wing > 0.0f ? wing : all;
}

Coefficients tunnel(const AircraftDef& def, float alphaDeg, float betaDeg, float airspeed, float rho,
                    const Controls& c) {
	Coefficients out;
	const float a = glm::radians(alphaDeg), b = glm::radians(betaDeg);
	// Held at identity orientation, so body = world. The air comes from (alpha, beta): the aircraft
	// moves through still air the opposite way.
	const glm::vec3 dir(std::cos(a) * std::cos(b), -std::sin(a) * std::cos(b), std::sin(b));
	BodyState s;
	s.velocity = dir * airspeed;
	Controls cc = clamped(c);
	cc.throttle = 0.0f;  // aerodynamic coefficients only
	ForceReport r = evaluate(def, s, cc, Environment{}, rho, false);

	glm::vec3 aeroForce = r.lift + r.drag;
	glm::vec3 liftAxis = AXIS_Y - glm::dot(AXIS_Y, dir) * dir;
	float lLen = glm::length(liftAxis);
	liftAxis = lLen > 1e-6f ? liftAxis / lLen : -AXIS_X;
	out.lift = glm::dot(aeroForce, liftAxis);
	out.drag = -glm::dot(aeroForce, dir);
	out.pitchMoment = r.torque.z;

	float qS = 0.5f * rho * airspeed * airspeed * referenceArea(def);
	if (qS > 1e-6f) {
		out.CL = out.lift / qS;
		out.CD = out.drag / qS;
		out.Cm = out.pitchMoment / (qS * meanChord(def));
	}
	return out;
}

// Newton on (alpha, elevator, throttle) for zero net force and zero pitching moment in level,
// wings-level, straight flight. Controls are left unclamped while solving so the residual stays
// smooth; the answer is only ok if it is inside the stops and the wing is not stalled.
Trim trimLevel(const AircraftDef& def, float airspeed, float altitudeM) {
	Trim t;
	if (!(airspeed > MIN_FLOW) || def.mass <= 0.0f) return t;
	const float rho = airDensity(altitudeM);
	const float W = def.mass * GRAVITY;
	const float cbar = std::max(meanChord(def), 1e-3f);

	auto evalAt = [&](const glm::vec3& x) {
		BodyState s;
		s.position = glm::vec3(0.0f, altitudeM, 0.0f);
		s.orientation = glm::angleAxis(x.x, AXIS_Z);  // pitch = alpha: the velocity is level along +X
		s.velocity = glm::vec3(airspeed, 0.0f, 0.0f);
		Controls c;
		c.elevator = x.y;
		c.throttle = x.z;
		return evaluate(def, s, c, Environment{}, rho, true);
	};
	auto residual = [&](const glm::vec3& x) {
		ForceReport r = evalAt(x);
		return glm::vec3(r.force.x / W, r.force.y / W, r.torque.z / (W * cbar));
	};

	glm::vec3 x(0.0f, 0.0f, 0.3f);  // alpha (rad), elevator, throttle
	glm::vec3 f = residual(x);
	for (int iter = 0; iter < 60; ++iter) {
		if (std::max({std::fabs(f.x), std::fabs(f.y), std::fabs(f.z)}) < 1e-6f) break;
		glm::mat3 J;
		const float hstep[3] = {1e-3f, 1e-3f, 1e-3f};
		for (int k = 0; k < 3; ++k) {
			glm::vec3 xp = x;
			xp[k] += hstep[k];
			J[k] = (residual(xp) - f) / hstep[k];  // column k = d residual / d x_k
		}
		if (std::fabs(glm::determinant(J)) < 1e-12f) break;
		glm::vec3 dx = -(glm::inverse(J) * f);
		dx.x = std::clamp(dx.x, -0.05f, 0.05f);  // ~3 deg a step: walk up the lift curve, do not jump past stall
		dx.y = std::clamp(dx.y, -0.5f, 0.5f);
		dx.z = std::clamp(dx.z, -0.5f, 0.5f);
		x += dx;
		f = residual(x);
	}

	t.alphaDeg = glm::degrees(x.x);
	t.elevator = x.y;
	t.throttle = x.z;
	bool converged = std::max({std::fabs(f.x), std::fabs(f.y), std::fabs(f.z)}) < 1e-4f;
	bool wingFlying = true;
	ForceReport r = evalAt(x);
	for (size_t i = 0; i < def.surfaces.size(); ++i)
		if (def.surfaces[i].mainWing && r.surfaces[i].stalled) wingFlying = false;
	t.ok = converged && wingFlying && std::fabs(x.y) <= 1.0f && x.z >= 0.0f && x.z <= 1.0f &&
	       std::isfinite(x.x) && std::isfinite(x.y) && std::isfinite(x.z);
	return t;
}

BodyState trimmedState(const AircraftDef&, const Trim& t, float airspeed, const glm::vec3& position, float yawDeg) {
	BodyState s;
	s.position = position;
	s.orientation = orientationFromEuler(yawDeg, t.alphaDeg, 0.0f);
	float y = glm::radians(yawDeg);
	s.velocity = glm::vec3(std::cos(y), 0.0f, std::sin(y)) * airspeed;
	return s;
}

// ---------------------------------------------------------------------------------------------
// The BLACKBOX trainer: a T-6-class turboprop (stall ~41-43 m/s, ~140 m/s flat out), so the sim keeps
// the speeds the arcade tuning had. It is flown on a keyboard and replaces an auto-levelling arcade
// model, so it is rigged to be forgiving hands-off (leader's handling targets in aero.h):
//   - tail incidence trims elevator 0 at ~78 m/s: let go of the keys and it settles there;
//   - big effective dihedral (13 deg; stands in for the fuselage/wing-position effects this model
//     lacks) makes the spiral mode convergent: a 15 deg bank decays to ~6 deg in 30 s;
//   - elevator authority stops just short of the stall: full up holds the wing ~1.5 deg below it,
//     so a slewed full pull at 80 m/s peaks ~3.4 g without stalling (a bang-bang pull touches it). Aerodynamic surfaces use realistic sizes; the contact points sit
// at the VISUAL box plane (plane_model.cpp: 5.6 m span, 5.2 m long) so nothing renders in the ground.
// Body frame: +X nose, +Y up, +Z right wing. The visual mesh is (x, y, z)_body = (-z, y, x)_mesh.
AircraftDef AircraftDef::trainer() {
	AircraftDef d;
	d.name = "trainer";
	d.mass = 2400.0f;
	// roll, yaw, pitch. A flat airframe has I_yaw ~ I_roll + I_pitch, and no mass distribution can exceed it
	// (each principal moment is at most the sum of the other two).
	d.inertia = glm::vec3(4500.0f, 9400.0f, 5000.0f);
	d.maxThrust = 11000.0f;
	d.propZeroThrustSpeed = 260.0f;
	d.maxSteerDeg = 30.0f;
	d.wingSpan = 10.2f;

	// --- Wing: 16.3 m^2, AR 6.4, four panels so roll damping and aileron moments come out of omega x r.
	// Aerodynamic centre slightly ahead of the CG; the tail provides the static margin.
	const float dihedralDeg = 13.0f;
	const float wingX = 0.10f;
	Airfoil wingFoil;
	wingFoil.cl0 = 0.25f;         // camber
	wingFoil.clAlpha = 4.8f;      // 2 pi / (1 + 2 / AR)
	wingFoil.alphaStallDeg = 14.0f;
	wingFoil.cd0 = 0.012f;
	wingFoil.inducedK = 0.062f;   // 1 / (pi e AR), e = 0.8
	struct Panel { const char* name; float z, area; Control control; };
	const Panel panels[4] = {
		{"wing_left_outer", -3.8f, 3.75f, Control::AileronLeft},
		{"wing_left_inner", -1.5f, 4.40f, Control::None},
		{"wing_right_inner", 1.5f, 4.40f, Control::None},
		{"wing_right_outer", 3.8f, 3.75f, Control::AileronRight},
	};
	const float dih = glm::radians(dihedralDeg);
	for (const Panel& p : panels) {
		Surface s;
		s.name = p.name;
		float side = p.z < 0.0f ? -1.0f : 1.0f;
		s.position = glm::vec3(wingX, std::fabs(p.z) * std::tan(dih), p.z);
		s.normal = glm::vec3(0.0f, std::cos(dih), -side * std::sin(dih));  // tilted inboard: tips up
		s.area = p.area;
		s.incidenceDeg = 1.5f;
		s.foil = wingFoil;
		s.control = p.control;
		s.maxDeflectionDeg = p.control == Control::None ? 0.0f : 5.0f;
		s.mainWing = true;
		d.surfaces.push_back(s);
	}

	// --- Horizontal tail (all-moving equivalent: the elevator changes its incidence).
	{
		Surface s;
		s.name = "tailplane";
		s.position = glm::vec3(-5.0f, 0.3f, 0.0f);
		s.normal = AXIS_Y;
		s.area = 3.0f;
		s.incidenceDeg = 0.6f;  // sets the hands-off (elevator 0) trim speed
		s.foil.cl0 = 0.0f;
		s.foil.clAlpha = 4.2f;
		s.foil.alphaStallDeg = 16.0f;
		s.foil.cd0 = 0.012f;
		s.foil.inducedK = 0.08f;
		s.control = Control::Elevator;
		s.maxDeflectionDeg = 10.5f;  // full up holds the wing just below its stall
		d.surfaces.push_back(s);
	}
	// --- Fin + rudder.
	{
		Surface s;
		s.name = "fin";
		s.position = glm::vec3(-5.1f, 0.9f, 0.0f);
		s.normal = AXIS_Z;
		s.area = 2.0f;
		s.foil.cl0 = 0.0f;
		s.foil.clAlpha = 3.0f;
		s.foil.alphaStallDeg = 18.0f;
		s.foil.cd0 = 0.012f;
		s.foil.inducedK = 0.1f;
		s.control = Control::Rudder;
		s.maxDeflectionDeg = 15.0f;
		d.surfaces.push_back(s);
	}
	// --- Fuselage: drag only (Cl 0, never stalls), at the CG so it makes no moment.
	{
		Surface s;
		s.name = "fuselage";
		s.position = glm::vec3(0.0f);
		s.normal = AXIS_Y;
		s.area = 1.0f;
		s.foil.cl0 = 0.0f;
		s.foil.clAlpha = 0.0f;
		s.foil.alphaStallDeg = 180.0f;
		s.foil.cd0 = 0.16f;
		s.foil.inducedK = 0.0f;
		d.surfaces.push_back(s);
	}

	// --- Gear. Loads at rest: nose 3.8 kN, each main 9.9 kN; stiffness is in the same ratio so all
	// three compress ~0.05 m and the aircraft sits level with the CG 1.25 - 0.05 = 1.2 m up.
	// Damping 0.1 s * stiffness: ~0.7 of critical on the heave mode.
	auto wheel = [](const char* name, glm::vec3 pos, float k, float brake, bool steers) {
		GearLeg g;
		g.name = name;
		g.position = pos;
		g.stiffness = k;
		g.damping = 0.1f * k;
		g.rollingFriction = 0.02f;
		g.brakingFriction = brake;
		g.lateralFriction = 0.8f;
		g.steers = steers;
		return g;
	};
	d.gear.push_back(wheel("nose_wheel", {1.8f, -1.25f, 0.0f}, 80000.0f, 0.0f, true));
	d.gear.push_back(wheel("left_main", {-0.35f, -1.25f, -1.2f}, 205000.0f, 0.6f, false));
	d.gear.push_back(wheel("right_main", {-0.35f, -1.25f, 1.2f}, 205000.0f, 0.6f, false));

	// --- Skids at the visual box plane's extremities: they only touch in a bad landing or upside down.
	auto skid = [](const char* name, glm::vec3 pos) {
		GearLeg g;
		g.name = name;
		g.position = pos;
		g.stiffness = 400000.0f;
		g.damping = 40000.0f;
		g.rollingFriction = 0.5f;
		g.brakingFriction = 0.0f;
		g.lateralFriction = 0.5f;
		return g;
	};
	d.gear.push_back(skid("left_wingtip", {0.0f, -0.09f, -2.8f}));
	d.gear.push_back(skid("right_wingtip", {0.0f, -0.09f, 2.8f}));
	d.gear.push_back(skid("tail", {-2.6f, -0.45f, 0.0f}));
	d.gear.push_back(skid("nose_belly", {2.6f, -0.45f, 0.0f}));
	d.gear.push_back(skid("canopy", {0.6f, 0.85f, 0.0f}));
	d.gear.push_back(skid("fin_top", {-2.0f, 1.1f, 0.0f}));
	return d;
}

}  // namespace aero
