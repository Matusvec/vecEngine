// Unit tests for vecEngine.
//
// Strategy: every test exercises pure logic that does NOT need an active GL
// context — terrain noise, frustum math, camera basis vectors. The test
// binary links the affected source files plus glad.c (so GL function-pointer
// symbols resolve) but never calls into the loader, so it runs headless.

#include "renderer/camera.h"
#include "renderer/frustum.h"
#include "world/terrain.h"
#include "blackbox/holds.h"
#include "renderer/obj_loader.h"
#include "game/flight_controller.h"
#include "game/aero_flight.h"
#include "physics/aero.h"

#include <glm/glm.hpp>
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/quaternion.hpp>

#include <algorithm>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <fstream>
#include <limits>
#include <string>
#include <utility>
#include <vector>

namespace {

int totalChecks  = 0;
int failedChecks = 0;

void check(bool cond, const char* name) {
	++totalChecks;
	if (cond) {
		std::printf("  [PASS] %s\n", name);
	} else {
		++failedChecks;
		std::printf("  [FAIL] %s\n", name);
	}
}

bool nearly(float a, float b, float eps = 1e-4f) {
	return std::fabs(a - b) < eps;
}

}  // namespace

// =============================================================================
// Test 1: Terrain::heightAt is deterministic.
// The procedural-noise data structure must produce the same value for the same
// input every time, otherwise crater placement, grass placement, ring seeding,
// and crash detection would all drift between frames.
// =============================================================================
void test_heightAt_deterministic() {
	std::printf("Test 1: Terrain::heightAt is deterministic\n");
	float a = Terrain::heightAt(123.4f, -567.8f);
	float b = Terrain::heightAt(123.4f, -567.8f);
	float c = Terrain::heightAt(0.0f, 0.0f);
	float d = Terrain::heightAt(0.0f, 0.0f);
	check(nearly(a, b, 1e-5f), "same (x,z) returns the same height");
	check(nearly(c, d, 1e-5f), "same (0,0) returns the same height twice");
}

// =============================================================================
// Test 2: Terrain::heightAt produces variation across the world.
// If the noise function returned a constant we'd silently lose all terrain
// shape — this guarantees the FBM stack is actually doing something.
// =============================================================================
void test_heightAt_varies() {
	std::printf("Test 2: Terrain::heightAt varies across the world\n");
	float h00   = Terrain::heightAt(   0.0f,    0.0f);
	float h500  = Terrain::heightAt( 500.0f,  500.0f);
	float h_500 = Terrain::heightAt(-500.0f,  500.0f);

	check(std::fabs(h00 - h500)   > 1.0f, "(0,0) differs from (500,500) by >1 unit");
	check(std::fabs(h00 - h_500)  > 1.0f, "(0,0) differs from (-500,500) by >1 unit");
	check(std::fabs(h500 - h_500) > 1.0f, "(500,500) differs from (-500,500) by >1 unit");
}

// =============================================================================
// Test 3: Frustum::containsSphere returns the right answer.
// This is the core of terrain LOD culling. A bug here either renders
// invisible chunks (perf hit) or culls visible ones (popping holes in the world).
// =============================================================================
void test_frustum_culling() {
	std::printf("Test 3: Frustum::containsSphere\n");
	Frustum f;
	glm::mat4 proj = glm::perspective(glm::radians(60.0f), 1.0f, 0.1f, 100.0f);
	glm::mat4 view = glm::lookAt(
		glm::vec3(0.0f, 0.0f, 5.0f),  // eye
		glm::vec3(0.0f, 0.0f, 0.0f),  // look-at
		glm::vec3(0.0f, 1.0f, 0.0f));
	f.update(proj * view);

	check( f.containsSphere(glm::vec3(0.0f, 0.0f,    0.0f), 1.0f),
	       "sphere at look-at target is inside");
	check(!f.containsSphere(glm::vec3(0.0f, 0.0f, 1000.0f), 1.0f),
	       "sphere far behind camera is outside");
	check(!f.containsSphere(glm::vec3(0.0f, 1000.0f,   0.0f), 1.0f),
	       "sphere far above camera is outside");
}

// =============================================================================
// Test 4: Camera::updateVectors produces correct front vector for known angles.
// Yaw/pitch convention is the foundation of every renderer: missile fire
// direction, plane orientation, view matrix. Sign errors here are why your
// LEFT key turned right last week.
// =============================================================================
void test_camera_basis_vectors() {
	std::printf("Test 4: Camera::updateVectors basis vectors\n");

	// yaw = -90 → front along -Z (looking forward into screen).
	Camera cam(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), -90.0f, 0.0f);
	check(nearly(cam.front.x,  0.0f, 1e-3f), "yaw=-90 -> front.x ~ 0");
	check(nearly(cam.front.y,  0.0f, 1e-3f), "yaw=-90 -> front.y ~ 0");
	check(nearly(cam.front.z, -1.0f, 1e-3f), "yaw=-90 -> front.z ~ -1");

	// yaw = 0 → front along +X.
	Camera cam2(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), 0.0f, 0.0f);
	check(nearly(cam2.front.x, 1.0f, 1e-3f), "yaw=0 -> front.x ~ 1");
	check(nearly(cam2.front.z, 0.0f, 1e-3f), "yaw=0 -> front.z ~ 0");

	// Pitch up by 90 → front straight up.
	Camera cam3(glm::vec3(0.0f), glm::vec3(0.0f, 1.0f, 0.0f), -90.0f, 90.0f);
	check(nearly(cam3.front.y, 1.0f, 1e-3f), "pitch=90 -> front.y ~ 1");
}


// =============================================================================
// Test 5 (BLACKBOX): Holds reads the bridge file and re-reads after the interval.
// =============================================================================
void test_holds_parsing() {
	std::printf("Test: Holds parsing\n");
	const char* path = "/tmp/vecengine_holds_test.json";
	{ std::ofstream f(path); f << "{\"held\": [\"N101\", \"N104\"], \"updated\": \"x\"}"; }
	Holds holds(path);
	holds.poll(0.0);
	check(holds.isHeld("N101") && holds.isHeld("N104") && !holds.isHeld("N103"), "parses held tails");

	{ std::ofstream f(path); f << "{\"held\": []}"; }
	holds.poll(1.0);
	check(holds.isHeld("N101"), "does not re-read before the interval");
	holds.poll(3.0);
	check(!holds.isHeld("N101"), "re-reads after the interval and clears");

	Holds missing("/tmp/does_not_exist_vecengine.json");
	missing.poll(0.0);
	check(!missing.isHeld("N101"), "missing file means nothing held");
}


// =============================================================================
// Test 6: OBJ parser handles quads, missing normals, and normalises size/centre.
// =============================================================================
void test_obj_parser() {
	std::printf("Test: OBJ parser\n");
	const char* path = "/tmp/vecengine_test.obj";
	{ std::ofstream f(path); f << "# box 2 wide, 1 tall, 4 long, offset from origin\n"
	    "v 10 0 0\nv 12 0 0\nv 12 1 0\nv 10 1 0\nv 10 0 4\nv 12 0 4\nv 12 1 4\nv 10 1 4\n"
	    "f 1 2 3 4\nf 5 6 7 8\nf -8 -7 -3 -4\n"; }
	std::vector<Vertex> v; std::vector<unsigned int> idx;
	check(parseObj(path, 5.6f, 0.0f, v, idx), "parses a file");
	check(idx.size() == 3 * 2 * 3, "three quads fan into six triangles");
	float minX = 1e9f, maxX = -1e9f, cx = 0.0f;
	for (const auto& vert : v) { minX = std::min(minX, vert.position.x); maxX = std::max(maxX, vert.position.x); cx += vert.position.x; }
	check(nearly(maxX - minX, 5.6f, 1e-3f), "scaled to the target width");
	check(nearly(cx / (float)v.size(), 0.0f, 1e-3f), "recentred on the origin");
	check(nearly(std::fabs(v[0].normal.z), 1.0f, 1e-3f), "flat normal generated for a face without vn");
	check(!parseObj("/tmp/does_not_exist.obj", 1.0f, 0.0f, v, idx), "missing file returns false");
}

// ---------------------------------------------------------------------------
// FlightController ground model (the BLACKBOX app's flat airfield settings)
// ---------------------------------------------------------------------------
FlightController groundedPlane(Camera& cam, float groundY) {
	FlightController c(cam, {0.0f, groundY, 0.0f});
	c.mouseTrim = false;
	c.minSpeed = 0.0f; c.maxSpeed = 150.0f; c.speedSmoothing = 0.5f; c.gravityGain = 120.0f;
	c.maxPitch = 25.0f; c.maxRoll = 60.0f; c.stallSpeed = 40.0f;
	c.groundY = groundY;
	c.velocity = glm::vec3(0.0f);
	c.throttle = 0.0f;
	return c;
}

void test_ground_model() {
	std::printf("[ground model]\n");
	const float G = 31.2f;
	Camera cam({0.0f, G, 0.0f}, {0.0f, 1.0f, 0.0f}, -90.0f, 0.0f);

	// Idle on the ground with speed: rolls to a stop, never leaves the surface.
	{
		FlightController c = groundedPlane(cam, G);
		c.velocity = c.forward() * 30.0f;
		for (int i = 0; i < 600; ++i) c.step(1.0f / 60.0f, {});
		check(c.speed() < 0.01f, "idle on the ground rolls to a full stop within 10 s");
		check(c.onGround() && nearly(c.position.y, G, 1e-3f), "stays on the surface while rolling");
	}
	{
		// Full throttle from rest: rotates by itself and gets airborne.
		FlightController c = groundedPlane(cam, G);
		c.throttle = 0.8f;
		for (int i = 0; i < 600; ++i) c.step(1.0f / 60.0f, {});
		check(!c.onGround() && c.position.y > G + 5.0f, "throttle up from rest takes off within 10 s");
	}
	{
	// Banking hard just above the ground: the wingtip never goes below the surface.
	FlightController c = groundedPlane(cam, G);
	c.position.y = G + 0.5f; c.throttle = 0.8f; c.velocity = c.forward() * 100.0f;
	FlightInput bank; bank.rollAxis = 1.0f; bank.pitchAxis = -1.0f;  // roll right, push nose down
	float minTip = 1e9f;
	for (int i = 0; i < 300; ++i) {
		c.step(1.0f / 60.0f, bank);
		float tip = c.position.y - c.halfSpan * std::fabs(std::sin(glm::radians(c.roll)));
		minTip = std::min(minTip, tip);
	}
	check(minTip >= G - c.gearHeight - 1e-3f, "wingtip stays above the surface while banking low");
	}
	{
		// Airborne at idle: speed decays below stall and the nose drops (no invisible speed floor).
		FlightController c = groundedPlane(cam, G);
		c.position.y = G + 500.0f; c.velocity = c.forward() * 100.0f;
		for (int i = 0; i < 900; ++i) c.step(1.0f / 60.0f, {});
		check(c.speed() < 100.0f && c.pitch < 0.0f, "idle in the air bleeds speed and the nose drops");
	}
}

// =============================================================================
// Aerodynamics: include/physics/aero.h (the rigid-body model) and the AeroFlight
// adapter (include/game/aero_flight.h).
//
// The numbers come from the CONTRACT TARGETS block at the bottom of aero.h. A check
// never loosens a target to get a pass, and each one prints what it measured, so a
// failure can go straight to its owner. dt = 1/60 unless the test is about dt.
// Every loop is bounded, so a stubbed or diverging model fails instead of hanging.
// Scenarios that start from a trim also require trim.ok, so a model that does
// nothing can't pass them by standing still.
// =============================================================================
namespace {

const float kDt = 1.0f / 60.0f;
const float kSurface = 31.2f;  // ground height for the ground tests; not 0, so nothing can assume y = 0
const float kGrav = 9.81f;
const float kInf = std::numeric_limits<float>::infinity();
const glm::vec3 kNose{1.0f, 0.0f, 0.0f}, kUp{0.0f, 1.0f, 0.0f}, kRight{0.0f, 0.0f, 1.0f};  // body axes

std::string strf(const char* fmt, ...) {
	char buf[512];
	va_list ap;
	va_start(ap, fmt);
	std::vsnprintf(buf, sizeof buf, fmt, ap);
	va_end(ap);
	return buf;
}

void check(bool cond, const std::string& name) { check(cond, name.c_str()); }

// Running max/min that latch NaN, so a model that blows up can't slip past a comparison.
void trackMax(float& m, float v) { if (!std::isnan(m) && (std::isnan(v) || v > m)) m = v; }
void trackMin(float& m, float v) { if (!std::isnan(m) && (std::isnan(v) || v < m)) m = v; }

bool allFinite(const glm::vec3& v) { return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z); }
bool allFinite(const glm::quat& q) {
	return std::isfinite(q.w) && std::isfinite(q.x) && std::isfinite(q.y) && std::isfinite(q.z);
}
bool allFinite(const aero::BodyState& s) {
	return allFinite(s.position) && allFinite(s.velocity) && allFinite(s.angularVelocity) && allFinite(s.orientation);
}
bool allFinite(const aero::ForceReport& r) {
	return allFinite(r.force) && allFinite(r.torque) && std::isfinite(r.airspeed)
	    && std::isfinite(r.alphaDeg) && std::isfinite(r.betaDeg) && std::isfinite(r.rho);
}
bool allFinite(const aero::Coefficients& c) {
	return std::isfinite(c.CL) && std::isfinite(c.CD) && std::isfinite(c.Cm)
	    && std::isfinite(c.lift) && std::isfinite(c.drag) && std::isfinite(c.pitchMoment);
}

float horizSpeed(const glm::vec3& v) { return std::sqrt(v.x * v.x + v.z * v.z); }
float horizDist(const glm::vec3& a, const glm::vec3& b) { return horizSpeed(a - b); }

// Bank angle in degrees, + = right wing down (the engine's roll).
float bankDeg(const aero::BodyState& s) {
	const glm::vec3 up = s.orientation * kUp, right = s.orientation * kRight;
	return glm::degrees(std::atan2(-right.y, up.y));
}

// The reference wing: the largest surface flagged mainWing.
const aero::Surface* mainWing(const aero::AircraftDef& def) {
	const aero::Surface* best = nullptr;
	for (const aero::Surface& s : def.surfaces)
		if (s.mainWing && (!best || s.area > best->area)) best = &s;
	return best;
}

aero::Environment groundAt(float y) {
	aero::Environment e;
	e.groundHeight = y;
	return e;
}

aero::Controls controlsFor(const aero::Trim& t) {
	aero::Controls c;
	c.throttle = t.throttle;
	c.elevator = t.elevator;
	return c;
}

// Lowered onto its wheels: level, nose +X, at rest, the lowest gear leg touching kSurface but uncompressed.
aero::BodyState onWheels(const aero::AircraftDef& def) {
	float lowest = 0.0f;
	for (const aero::GearLeg& g : def.gear) lowest = std::min(lowest, g.position.y);
	aero::BodyState s;
	s.position = {0.0f, kSurface - lowest, 0.0f};
	return s;
}

// The static-rest scenario: onWheels, then 3 s at idle with the brakes on.
aero::BodyState parked(const aero::AircraftDef& def, aero::ForceReport* report = nullptr) {
	aero::BodyState s = onWheels(def);
	aero::Controls c;
	c.brake = 1.0f;
	aero::ForceReport r;
	for (int i = 0; i < 3 * 60; ++i) r = aero::step(def, s, c, groundAt(kSurface), kDt);
	if (report) *report = r;
	return s;
}

}  // namespace

// ---------------------------------------------------------------------------
// [aero atmosphere] ISA troposphere.
// ---------------------------------------------------------------------------
void test_aero_atmosphere() {
	std::printf("[aero atmosphere]\n");
	const float r0 = aero::airDensity(0.0f), r11 = aero::airDensity(11000.0f);
	check(nearly(r0, 1.225f, 0.001f), strf("rho(0) = 1.225 +-0.001 (got %.4f)", r0));
	check(nearly(r11, 0.364f, 0.005f), strf("rho(11000) = 0.364 +-0.005 (got %.4f)", r11));
	bool falls = true;
	int badAt = 0;
	float prev = r0;
	for (int h = 250; h <= 11000; h += 250) {
		const float r = aero::airDensity((float)h);
		if (!(r < prev)) { falls = false; badAt = h; break; }
		prev = r;
	}
	check(falls, strf("rho strictly decreases from 0 to 11000 m in 250 m steps%s",
	                  falls ? "" : strf(" (not at %d m)", badAt).c_str()));
}

// ---------------------------------------------------------------------------
// [aero airfoil] Linear lift to the stall, Cl peaks there and drops after;
// Cd >= cd0 everywhere, Cd = cd0 + K Cl^2 below the stall.
// ---------------------------------------------------------------------------
void checkAirfoil(const aero::Airfoil& f, const char* tag) {
	const float stall = f.alphaStallDeg;

	// From -5 deg up to the stall in 0.5 deg steps: the linear region.
	float clErr = 0.0f, cdErr = 0.0f;
	std::vector<std::pair<float, float>> pts;  // (|Cl|, Cd)
	for (int k = 0; k <= 200; ++k) {
		const float aDeg = -5.0f + 0.5f * k;
		if (aDeg > stall + 1e-4f) break;
		const float a = glm::radians(aDeg);
		const float cl = f.cl(a), cd = f.cd(a);
		const float wantCl = f.cl0 + f.clAlpha * a;
		const float wantCd = f.cd0 + f.inducedK * wantCl * wantCl;
		trackMax(clErr, std::fabs(cl - wantCl));
		trackMax(cdErr, std::fabs(cd - wantCd) / wantCd);
		pts.push_back({std::fabs(cl), cd});
	}
	check(clErr <= 0.005f, strf("%s: Cl = cl0 + clAlpha*alpha from -5 deg to the stall (max |error| %.4f)", tag, clErr));

	float peak = -kInf, peakAt = NAN;
	for (int k = 0; k <= 400; ++k) {
		const float aDeg = 0.1f * k;
		const float cl = f.cl(glm::radians(aDeg));
		if (std::isnan(cl)) { peakAt = NAN; break; }
		if (cl > peak) { peak = cl; peakAt = aDeg; }
	}
	check(std::fabs(peakAt - stall) <= 0.5f,
	      strf("%s: Cl peaks at alphaStallDeg %.1f, searching 0..40 deg (peak %.3f at %.1f deg)", tag, stall, peak, peakAt));

	const float clStall = f.cl(glm::radians(stall));
	const float cl3 = f.cl(glm::radians(stall + 3.0f)), cl10 = f.cl(glm::radians(stall + 10.0f));
	check(cl3 < clStall && cl10 < clStall,
	      strf("%s: Cl drops past the stall (%.3f at stall, %.3f at +3 deg, %.3f at +10 deg)", tag, clStall, cl3, cl10));

	float minCd = kInf;
	for (int aDeg = -90; aDeg <= 90; ++aDeg) trackMin(minCd, f.cd(glm::radians((float)aDeg)));
	check(minCd >= f.cd0 - 1e-6f, strf("%s: Cd >= cd0 from -90 to 90 deg (min %.4f, cd0 %.4f)", tag, minCd, f.cd0));
	check(cdErr <= 0.01f, strf("%s: Cd = cd0 + inducedK*Cl^2 below the stall (max error %.2f%%)", tag, 100.0f * cdErr));

	int pairs = 0, outOfOrder = 0;
	for (const auto& a : pts)
		for (const auto& b : pts)
			if (a.first > b.first + 0.02f) {
				++pairs;
				if (!(a.second > b.second)) ++outOfOrder;
			}
	check(pairs > 0 && outOfOrder == 0,
	      strf("%s: Cd grows with |Cl| below the stall (%d of %d pairs out of order)", tag, outOfOrder, pairs));
}

void test_aero_airfoil() {
	std::printf("[aero airfoil]\n");
	checkAirfoil(aero::Airfoil{}, "default foil");
	aero::Airfoil cambered;
	cambered.cl0 = 0.3f;
	cambered.clAlpha = 4.6f;
	cambered.alphaStallDeg = 13.0f;
	cambered.cd0 = 0.03f;
	cambered.inducedK = 0.07f;
	checkAirfoil(cambered, "cambered foil");
}

// ---------------------------------------------------------------------------
// [aero tunnel] The trainer held in the free stream. Includes the contract's
// static-stability and max-L/D targets.
// ---------------------------------------------------------------------------
void test_aero_tunnel() {
	std::printf("[aero tunnel]\n");
	const aero::AircraftDef def = aero::AircraftDef::trainer();
	const float S = aero::referenceArea(def);

	// Lift scales with rho at the same airspeed, and with V^2 at the same rho.
	const aero::Coefficients base = aero::tunnel(def, 5.0f, 0.0f, 60.0f, 1.225f);
	const aero::Coefficients thin = aero::tunnel(def, 5.0f, 0.0f, 60.0f, 0.6125f);
	const aero::Coefficients slow = aero::tunnel(def, 5.0f, 0.0f, 30.0f, 1.225f);
	const float rRho = base.lift / thin.lift, rV = base.lift / slow.lift;
	check(std::fabs(rRho - 2.0f) <= 0.02f,
	      strf("lift is proportional to rho: 1.225 vs 0.6125 at 60 m/s, alpha 5 (ratio %.4f, want 2 +-1%%)", rRho));
	check(std::fabs(rV - 4.0f) <= 0.04f,
	      strf("lift is proportional to V^2: 60 vs 30 m/s at rho 1.225, alpha 5 (ratio %.4f, want 4 +-1%%)", rV));
	const float qS = 0.5f * 1.225f * 60.0f * 60.0f * S;
	check(S > 0.0f && base.lift > 0.0f && std::fabs(base.CL * qS - base.lift) <= 0.01f * base.lift
	          && std::fabs(base.CD * qS - base.drag) <= 0.01f * base.drag,
	      strf("CL, CD = lift, drag over q * referenceArea (S %.2f m^2; CL %.4f vs %.4f; CD %.4f vs %.4f)",
	           S, base.CL, base.lift / qS, base.CD, base.drag / qS));

	// CL peaks where the main wing stalls: aircraft alpha = the foil's stall angle minus the wing's incidence.
	const aero::Surface* wing = mainWing(def);
	float clMax = -kInf, clMaxAt = NAN;
	for (int k = 0; k <= 160; ++k) {
		const float a = -10.0f + 0.25f * k;
		const float cl = aero::tunnel(def, a, 0.0f, 60.0f, 1.225f).CL;
		if (std::isnan(cl)) { clMaxAt = NAN; break; }
		if (cl > clMax) { clMax = cl; clMaxAt = a; }
	}
	const float wingStall = wing ? wing->foil.alphaStallDeg - wing->incidenceDeg : NAN;
	check(wing != nullptr && std::fabs(clMaxAt - wingStall) <= 1.0f,
	      strf("CL peaks at the main wing's stall, alphaStall - incidence, +-1 deg (CLmax %.3f at %.2f deg; wing stalls at %.2f)",
	           clMax, clMaxAt, wingStall));

	// Static stability (contract): Cm falls as alpha rises, over -4..10 deg.
	bool cmFalls = true;
	int cmBadAt = 0;
	float prevCm = aero::tunnel(def, -4.0f, 0.0f, 60.0f, 1.225f).Cm;
	const float cmStart = prevCm;
	for (int a = -3; a <= 10; ++a) {
		const float cm = aero::tunnel(def, (float)a, 0.0f, 60.0f, 1.225f).Cm;
		if (!(cm < prevCm)) { cmFalls = false; cmBadAt = a; break; }
		prevCm = cm;
	}
	const float cmSlope = (aero::tunnel(def, 10.0f, 0.0f, 60.0f, 1.225f).Cm - cmStart) / 14.0f;
	check(cmFalls, strf("static stability: Cm falls with alpha over -4..10 deg (mean dCm/dalpha %.5f /deg%s)",
	                    cmSlope, cmFalls ? "" : strf("; rises at %d deg", cmBadAt).c_str()));

	// Max L/D (contract): 8..16, searching alpha -4..20 deg.
	float bestLD = -kInf, bestLDAt = NAN;
	for (int k = 0; k <= 96; ++k) {
		const float a = -4.0f + 0.25f * k;
		const aero::Coefficients co = aero::tunnel(def, a, 0.0f, 60.0f, 1.225f);
		if (!(co.drag > 0.0f) || std::isnan(co.lift)) { bestLD = NAN; break; }
		if (co.lift / co.drag > bestLD) { bestLD = co.lift / co.drag; bestLDAt = a; }
	}
	check(bestLD >= 8.0f && bestLD <= 16.0f, strf("max L/D 8..16 (got %.2f at alpha %.2f)", bestLD, bestLDAt));
}

// ---------------------------------------------------------------------------
// [aero trainer targets] One check per CONTRACT TARGETS line (static stability and
// max L/D are in [aero tunnel]), plus the handling targets.
// ---------------------------------------------------------------------------
void test_aero_trainer_targets() {
	std::printf("[aero trainer targets]\n");
	const aero::AircraftDef def = aero::AircraftDef::trainer();
	const aero::Environment ground = groundAt(kSurface);
	const aero::Environment air;  // ground far below
	const float weight = def.mass * kGrav;

	// Static rest: lowered onto its wheels, the CG is 1.2 +-0.1 m above the ground at 3 s, then |vy| < 0.01.
	{
		aero::ForceReport r;
		aero::BodyState s = parked(def, &r);
		const float h = s.position.y - kSurface;
		aero::Controls c;
		c.brake = 1.0f;
		float maxVy = 0.0f;
		for (int i = 0; i < 2 * 60; ++i) {
			aero::step(def, s, c, ground, kDt);
			trackMax(maxVy, std::fabs(s.velocity.y));
		}
		check(!def.gear.empty() && r.onGround && std::fabs(h - 1.2f) <= 0.1f && maxVy < 0.01f,
		      strf("static rest: CG 1.2 +-0.1 m above the ground at 3 s, then |vy| < 0.01 "
		           "(%zu gear legs, onGround %d, CG %.3f m, max |vy| %.4f over 3..5 s)",
		           def.gear.size(), (int)r.onGround, h, maxVy));
	}

	// Clean 1 g stall at sea level: the lowest speed trimLevel can hold (it refuses past the wing's stall).
	// The tunnel's CLmax at elevator 0 is printed alongside as a cross-check.
	{
		float vs = NAN;
		for (int k = 0; k <= 400; ++k) {
			const float v = 20.0f + 0.25f * k;
			if (aero::trimLevel(def, v, 0.0f).ok) { vs = v; break; }
		}
		const float rho0 = aero::airDensity(0.0f);
		float clMax = -kInf;
		for (int k = 0; k <= 160; ++k) trackMax(clMax, aero::tunnel(def, -10.0f + 0.25f * k, 0.0f, 40.0f, rho0).CL);
		const float vsTunnel = std::sqrt(2.0f * weight / (rho0 * aero::referenceArea(def) * clMax));
		check(vs >= 38.0f && vs <= 45.0f,
		      strf("clean 1 g stall at sea level 38..45 m/s (lowest trimmable %.2f m/s; tunnel CLmax %.3f gives %.1f m/s)",
		           vs, clMax, vsTunnel));
	}

	// Takeoff: full throttle from rest, elevator +1 once airspeed > 40 m/s; airborne inside 30 s and 1000 m.
	// Airborne = the CG has climbed 5 m above its rest height; liftoff = the last wheel contact before that.
	{
		aero::BodyState s = parked(def);
		const float restY = s.position.y;
		const glm::vec3 start = s.position;
		aero::Controls c;
		c.throttle = 1.0f;
		bool rolled = false, airborne = false;
		float liftoffT = NAN, liftoffDist = NAN;
		for (int i = 1; i <= 60 * 60 && !airborne; ++i) {
			const aero::ForceReport r = aero::step(def, s, c, ground, kDt);
			if (r.airspeed > 40.0f) c.elevator = 1.0f;
			if (r.onGround) {
				rolled = true;
				liftoffT = i * kDt;
				liftoffDist = horizDist(s.position, start);
			}
			airborne = s.position.y > restY + 5.0f;
			if (!allFinite(s)) break;
		}
		check(rolled && airborne && liftoffT < 30.0f && liftoffDist < 1000.0f,
		      strf("takeoff: full throttle, elevator +1 past 40 m/s, airborne inside 30 s and 1000 m "
		           "(last wheel contact %.1f s, %.0f m; climbed 5 m: %s)",
		           liftoffT, liftoffDist, airborne ? "yes" : "no"));
	}

	// Max level speed, full throttle, sea level: the highest speed trimLevel can hold (it refuses past full throttle).
	{
		float vmax = NAN, thr = NAN;
		for (int v = 300; v >= 20; --v) {
			const aero::Trim t = aero::trimLevel(def, (float)v, 0.0f);
			if (t.ok) { vmax = (float)v; thr = t.throttle; break; }
		}
		check(vmax >= 120.0f && vmax <= 160.0f,
		      strf("max level speed, full throttle, sea level 120..160 m/s (highest trimmable %.0f m/s at throttle %.3f)",
		           vmax, thr));
	}

	// Full aileron at 80 m/s: roll rate 50..120 deg/s, as the mean body roll rate over 0.5..1 s.
	{
		const aero::Trim t = aero::trimLevel(def, 80.0f, 500.0f);
		aero::BodyState s = aero::trimmedState(def, t, 80.0f, {0.0f, 500.0f, 0.0f}, 0.0f);
		aero::Controls c = controlsFor(t);
		c.aileron = 1.0f;
		float sum = 0.0f, wingtipY = NAN;
		int n = 0;
		for (int i = 1; i <= 60; ++i) {
			aero::step(def, s, c, air, kDt);
			if (i == 30) wingtipY = (s.orientation * kRight).y;
			if (i > 30) { sum += glm::degrees(s.angularVelocity.x); ++n; }
		}
		const float p = sum / n;
		check(t.ok && p >= 50.0f && p <= 120.0f,
		      strf("full aileron at 80 m/s: roll rate 50..120 deg/s (mean %.1f deg/s over 0.5..1 s)", p));
		check(t.ok && wingtipY < 0.0f,
		      strf("aileron +1 rolls right: right wingtip below the CG after 0.5 s (wingtip y %+.3f)", wingtipY));
	}

	// Idle + brake 1 on the ground from 30 m/s: stopped (< 0.1 m/s) inside 15 s.
	{
		aero::BodyState s = parked(def);
		glm::vec3 dir = s.orientation * kNose;
		dir.y = 0.0f;
		dir = glm::length(dir) > 1e-6f ? glm::normalize(dir) : kNose;
		s.velocity = dir * 30.0f;
		const glm::vec3 start = s.position;
		aero::Controls c;
		c.brake = 1.0f;
		for (int i = 0; i < 15 * 60; ++i) aero::step(def, s, c, ground, kDt);
		const float v = horizSpeed(s.velocity);
		check(v < 0.1f, strf("idle + brake 1 on the ground from 30 m/s stops inside 15 s (%.3f m/s at 15 s, rolled %.0f m)",
		                     v, horizDist(s.position, start)));
	}

	// Trim at 80 m/s, 500 m: ok, and holding the trimmed controls for 60 s keeps altitude within 30 m.
	// Also checks that trimmedState is the state trimLevel describes, at the engine's default heading.
	{
		const aero::Trim t = aero::trimLevel(def, 80.0f, 500.0f);
		const float yaw = -90.0f;
		aero::BodyState s = aero::trimmedState(def, t, 80.0f, {0.0f, 500.0f, 0.0f}, yaw);
		const aero::Controls c = controlsFor(t);
		const glm::vec3 fwd{std::cos(glm::radians(yaw)), 0.0f, std::sin(glm::radians(yaw))};
		const glm::vec3 nose = s.orientation * kNose;
		const float noseUpDeg = glm::degrees(std::asin(glm::clamp(nose.y, -1.0f, 1.0f)));
		const float velErr = glm::length(s.velocity - fwd * 80.0f);
		const float wingtipY = (s.orientation * kRight).y;
		const float noseOnHeading = glm::dot(glm::normalize(glm::vec3(nose.x, 0.0f, nose.z)), fwd);
		check(t.ok && velErr < 0.01f && std::fabs(noseUpDeg - t.alphaDeg) < 0.1f && std::fabs(wingtipY) < 1e-3f
		          && noseOnHeading > 0.9999f,
		      strf("trimmedState at yaw -90: 80 m/s along -Z, nose up by the trim alpha, wings level "
		           "(|dv| %.4f, nose up %.2f vs alpha %.2f, wingtip y %+.4f)", velErr, noseUpDeg, t.alphaDeg, wingtipY));

		const aero::ForceReport r = aero::computeForces(def, s, c, air);
		const float fRel = glm::length(r.force) / weight;
		const float pitchAcc = r.torque.z / def.inertia.z;
		check(t.ok && fRel < 0.01f && std::fabs(pitchAcc) < 0.01f && std::fabs(r.alphaDeg - t.alphaDeg) < 0.1f,
		      strf("trimmed state is in equilibrium: |F| < 1%% of weight, |pitch accel| < 0.01 rad/s^2, report alpha = trim "
		           "alpha (|F|/W %.4f, %.4f rad/s^2, alpha %.2f vs %.2f)", fRel, pitchAcc, r.alphaDeg, t.alphaDeg));

		float maxDev = 0.0f;
		for (int i = 0; i < 60 * 60; ++i) {
			aero::step(def, s, c, air, kDt);
			trackMax(maxDev, std::fabs(s.position.y - 500.0f));
		}
		check(t.ok && maxDev <= 30.0f,
		      strf("trim at 80 m/s, 500 m: ok, and the trimmed controls hold altitude within 30 m for 60 s "
		           "(ok %d, alpha %.2f, elevator %+.3f, throttle %.3f, max deviation %.1f m)",
		           (int)t.ok, t.alphaDeg, t.elevator, t.throttle, maxDev));
	}

	// Handling, hands-off rigging: elevator 0 at the throttle trimLevel gives for 80 m/s (500 m). After 120 s
	// the airspeed has settled in 70..85 m/s: every sample over 100..120 s is inside the band.
	{
		const aero::Trim t = aero::trimLevel(def, 80.0f, 500.0f);
		aero::BodyState s = aero::trimmedState(def, t, 80.0f, {0.0f, 500.0f, 0.0f}, 0.0f);
		aero::Controls c;
		c.throttle = t.throttle;
		float lo = kInf, hi = -kInf;
		for (int i = 1; i <= 120 * 60; ++i) {
			const aero::ForceReport r = aero::step(def, s, c, air, kDt);
			if (i > 100 * 60) { trackMin(lo, r.airspeed); trackMax(hi, r.airspeed); }
		}
		check(t.ok && lo >= 70.0f && hi <= 85.0f,
		      strf("hands-off rigging: elevator 0 at the 80 m/s trim throttle settles in 70..85 m/s "
		           "(%.1f..%.1f m/s over 100..120 s)", lo, hi));
	}

	// Handling, spiral stability: from a 15 deg right bank, trimmed at 80 m/s (500 m), hands-off (elevator 0,
	// aileron 0) at the trim throttle: |bank| < 10 deg at 30 s and never above the starting 15 deg.
	{
		const aero::Trim t = aero::trimLevel(def, 80.0f, 500.0f);
		aero::BodyState s = aero::trimmedState(def, t, 80.0f, {0.0f, 500.0f, 0.0f}, 0.0f);
		s.orientation = s.orientation * glm::angleAxis(glm::radians(15.0f), kNose);
		aero::Controls c;
		c.throttle = t.throttle;
		const float bank0 = bankDeg(s);
		float maxBank = std::fabs(bank0);
		for (int i = 0; i < 30 * 60; ++i) {
			aero::step(def, s, c, air, kDt);
			trackMax(maxBank, std::fabs(bankDeg(s)));
		}
		const float bank30 = bankDeg(s);
		check(t.ok && std::fabs(bank30) < 10.0f && maxBank <= 15.01f,
		      strf("spiral stability: from 15 deg bank at 80 m/s hands-off, |bank| < 10 deg at 30 s, never above 15 "
		           "(start %.2f, at 30 s %.2f, max %.2f)", bank0, bank30, maxBank));
	}

	// Handling, full elevator: +1 held from trim at 80 m/s, sea level. Load factor = |force - gravity| / (m g)
	// from the report, peak over 5 s: at or under 4.5 g (leader's ruling; below Va ~86 m/s full aft stick reaches
	// CLmax, (80/41)^2 ~ 3.8 g), and over 1.5 g so the pull actually registered.
	{
		const aero::Trim t = aero::trimLevel(def, 80.0f, 0.0f);
		aero::BodyState s = aero::trimmedState(def, t, 80.0f, {0.0f, 0.0f, 0.0f}, 0.0f);
		aero::Controls c = controlsFor(t);
		c.elevator = 1.0f;
		float peak = 0.0f;
		for (int i = 0; i < 5 * 60; ++i) {
			const aero::ForceReport r = aero::step(def, s, c, air, kDt);
			trackMax(peak, glm::length(r.force - r.gravity) / weight);
		}
		check(t.ok && peak > 1.5f && peak <= 4.5f,
		      strf("full elevator from trim at 80 m/s, sea level: peak load factor 1.5 < n <= 4.5 g (peak %.2f g)", peak));
	}
}

// ---------------------------------------------------------------------------
// [aero glide] Idle glide from 1000 m at the elevator that trims 70 m/s. 40 s to
// settle, then up to 80 s measured. Glide ratio = ground track / energy height
// lost (h + V^2/2g), so the phugoid's trades of speed for height cancel out.
// Compared with the tunnel's L/D at the mean alpha actually flown (report alpha).
// ---------------------------------------------------------------------------
void test_aero_glide() {
	std::printf("[aero glide]\n");
	const aero::AircraftDef def = aero::AircraftDef::trainer();
	const aero::Trim t = aero::trimLevel(def, 70.0f, 1000.0f);
	aero::BodyState s = aero::trimmedState(def, t, 70.0f, {0.0f, 1000.0f, 0.0f}, 0.0f);
	aero::Controls c;
	c.elevator = t.elevator;
	const aero::Environment env = groundAt(0.0f);
	for (int i = 0; i < 40 * 60; ++i) aero::step(def, s, c, env, kDt);

	auto energyHeight = [](const aero::BodyState& b) {
		return b.position.y + glm::dot(b.velocity, b.velocity) / (2.0f * kGrav);
	};
	const float e0 = energyHeight(s);
	double track = 0.0, alphaSum = 0.0, vSum = 0.0, rhoSum = 0.0;
	int n = 0;
	for (int i = 0; i < 80 * 60 && s.position.y > 150.0f; ++i) {
		const aero::ForceReport r = aero::step(def, s, c, env, kDt);
		track += horizSpeed(s.velocity) * kDt;
		alphaSum += r.alphaDeg;
		vSum += r.airspeed;
		rhoSum += r.rho;
		++n;
	}
	const float lost = e0 - energyHeight(s);
	const float glide = (float)track / lost;
	const float alpha = n ? (float)(alphaSum / n) : NAN;
	const float v = n ? (float)(vSum / n) : NAN;
	const float rho = n ? (float)(rhoSum / n) : NAN;
	const aero::Coefficients co = aero::tunnel(def, alpha, 0.0f, v, rho, c);
	const float ld = co.lift / co.drag;
	check(t.ok && std::fabs(glide - ld) <= 0.10f * ld,
	      strf("idle glide from 1000 m: track / energy height lost within 10%% of tunnel L/D at the alpha flown "
	           "(glide %.2f, L/D %.2f at alpha %.2f and %.1f m/s; %.0f m lost over %.0f s)",
	           glide, ld, alpha, v, lost, n * kDt));
}

// ---------------------------------------------------------------------------
// [aero robustness] Step size independence, hard landings, zero airspeed.
// ---------------------------------------------------------------------------
namespace {

// The same 10 s of flying from trim at 80 m/s, 500 m, in steps of 1/stepsPerSecond: aileron 0.5 at 2 s, centred
// at 4 s, elevator 0.3 over trim at 5 s, back at 7 s. The control changes land on whole steps at every rate.
struct Flown {
	aero::BodyState state;
	glm::vec3 start{0.0f};
	bool finite = true;
};

Flown flySequence(const aero::AircraftDef& def, int stepsPerSecond) {
	const aero::Trim t = aero::trimLevel(def, 80.0f, 500.0f);
	Flown f;
	f.state = aero::trimmedState(def, t, 80.0f, {0.0f, 500.0f, 0.0f}, 0.0f);
	f.start = f.state.position;
	aero::Controls c = controlsFor(t);
	const float dt = 1.0f / stepsPerSecond;
	for (int i = 0; i < 10 * stepsPerSecond; ++i) {
		if (i == 2 * stepsPerSecond) c.aileron = 0.5f;
		if (i == 4 * stepsPerSecond) c.aileron = 0.0f;
		if (i == 5 * stepsPerSecond) c.elevator = std::min(1.0f, t.elevator + 0.3f);
		if (i == 7 * stepsPerSecond) c.elevator = t.elevator;
		const aero::ForceReport r = aero::step(def, f.state, c, aero::Environment{}, dt);
		f.finite = f.finite && allFinite(f.state) && allFinite(r);
	}
	return f;
}

float angleBetweenDeg(const glm::quat& a, const glm::quat& b) {
	return glm::degrees(2.0f * std::acos(std::min(1.0f, std::fabs(glm::dot(a, b)))));
}

}  // namespace

void test_aero_robustness() {
	std::printf("[aero robustness]\n");
	const aero::AircraftDef def = aero::AircraftDef::trainer();

	// dt 1/20, and 0.25 s (the hitch cap), against 1/60 over the same 10 s.
	// Close = position within 1% of the distance flown, attitude within 2 deg.
	{
		const Flown ref = flySequence(def, 60);
		const float dist = glm::length(ref.state.position - ref.start);
		for (int rate : {20, 4}) {
			const Flown f = flySequence(def, rate);
			const float dPos = glm::length(f.state.position - ref.state.position);
			const float dAtt = angleBetweenDeg(f.state.orientation, ref.state.orientation);
			check(ref.finite && f.finite && dist > 100.0f && dPos <= 0.01f * dist && dAtt <= 2.0f,
			      strf("dt 1/%d vs 1/60 over 10 s of manoeuvring: no NaN, position within 1%% of the distance flown, "
			           "attitude within 2 deg (flew %.0f m; off by %.2f m, %.2f deg)", rate, dist, dPos, dAtt));
		}
	}

	// A 20 m/s sink onto the ground from 2 m up: gear contact, and the CG never goes below the surface.
	// At 1/60 and at the 0.25 s cap, where a naive integrator moves 5 m in one step and tunnels through.
	for (int rate : {60, 4}) {
		aero::BodyState s = onWheels(def);
		s.position.y += 2.0f;
		s.velocity = {0.0f, -20.0f, 0.0f};
		aero::Controls c;
		c.brake = 1.0f;
		bool touched = false, finite = true;
		float minCG = kInf;
		for (int i = 0; i < 4 * rate; ++i) {
			const aero::ForceReport r = aero::step(def, s, c, groundAt(kSurface), 1.0f / rate);
			touched = touched || r.onGround;
			finite = finite && allFinite(s);
			trackMin(minCG, s.position.y - kSurface);
		}
		check(touched && finite && minCG > 0.0f,
		      strf("20 m/s sink onto the ground at dt 1/%d: gear contact, no NaN, CG never below the surface "
		           "(lowest CG %.2f m, final %.2f m)", rate, minCG, s.position.y - kSurface));
	}

	// Firm touchdowns don't make the gear friction chatter (review regression). Wings level at a 5 deg landing
	// attitude, heading -90, 45 m/s with a 0.5 m/s sideways drift, sinking 3, 5 and 8 m/s, the lowest wheel 2 cm up.
	// The drift is a 0.6 deg crab, the kind every real touchdown has. Without it a symmetric touchdown has no
	// lateral slip for the friction to act on; only float noise would seed the instability, and the reference
	// roll rate would be ~0. Calls of dt = 1/240 are one substep each. For 0.3 s after first main-wheel contact:
	//   - lateral slip at each main wheel never flips sign on 3+ consecutive substeps. Only slips of 1 mm/s or more
	//     count; float noise is ~1e-5 m/s;
	//   - peak |roll rate| is within 25% of a reference run at dt = 1/2400 (one 1/2400 s substep per call).
	{
		struct Touchdown { bool contact = false; float peakRoll = 0.0f, maxSlip = 0.0f; int flipRun = 0; };
		auto touchdown = [&](float sink, int callsPerSecond) {
			const float yaw = glm::radians(-90.0f);
			const glm::vec3 fwd{std::cos(yaw), 0.0f, std::sin(yaw)}, right{-std::sin(yaw), 0.0f, std::cos(yaw)};
			aero::BodyState s;
			s.orientation = aero::orientationFromEuler(-90.0f, 5.0f, 0.0f);
			float lowest = kInf;
			for (const aero::GearLeg& g : def.gear) trackMin(lowest, (s.orientation * g.position).y);
			s.position = {0.0f, kSurface - lowest + 0.02f, 0.0f};
			s.velocity = fwd * 45.0f + right * 0.5f + glm::vec3(0.0f, -sink, 0.0f);
			const float dt = 1.0f / callsPerSecond;
			Touchdown td;
			float contactT = NAN;
			std::vector<float> prevSlip(def.gear.size(), 0.0f);
			std::vector<int> run(def.gear.size(), 0);
			for (int i = 1; i <= callsPerSecond; ++i) {
				aero::step(def, s, aero::Controls{}, groundAt(kSurface), dt);
				const float t = i * dt;
				const glm::vec3 omegaW = s.orientation * s.angularVelocity;
				glm::vec3 heading = s.orientation * kNose;
				heading.y = 0.0f;
				heading = glm::normalize(heading);
				const glm::vec3 side = glm::cross(kUp, heading);
				for (size_t k = 0; k < def.gear.size(); ++k) {
					const aero::GearLeg& g = def.gear[k];
					if (g.steers || !(g.brakingFriction > 0.0f)) continue;  // main wheels only
					const glm::vec3 rW = s.orientation * g.position;
					if (kSurface - (s.position.y + rW.y) <= 0.0f) { prevSlip[k] = 0.0f; run[k] = 0; continue; }
					if (std::isnan(contactT)) contactT = t;
					const float slip = glm::dot(s.velocity + glm::cross(omegaW, rW), side);
					if (t - contactT <= 0.3f) {
						td.contact = true;
						trackMax(td.maxSlip, std::fabs(slip));
						const bool flip = std::fabs(slip) >= 1e-3f && std::fabs(prevSlip[k]) >= 1e-3f && slip * prevSlip[k] < 0.0f;
						run[k] = flip ? run[k] + 1 : 0;
						td.flipRun = std::max(td.flipRun, run[k]);
					}
					prevSlip[k] = slip;
				}
				if (!std::isnan(contactT) && t - contactT <= 0.3f) trackMax(td.peakRoll, std::fabs(s.angularVelocity.x));
			}
			return td;
		};
		for (float sink : {3.0f, 5.0f, 8.0f}) {
			const Touchdown a = touchdown(sink, 240), ref = touchdown(sink, 2400);
			check(a.contact && a.flipRun < 3,
			      strf("%.0f m/s sink touchdown: main-wheel lateral slip never alternates sign on 3+ consecutive substeps "
			           "(longest run %d, max slip %.3f m/s)", sink, a.flipRun, a.maxSlip));
			check(a.contact && ref.contact && ref.peakRoll > 0.0f && std::fabs(a.peakRoll / ref.peakRoll - 1.0f) <= 0.25f,
			      strf("%.0f m/s sink touchdown: peak roll rate within 25%% of a 1/2400 s reference (%.4f vs %.4f rad/s, x%.3f)",
			           sink, a.peakRoll, ref.peakRoll, a.peakRoll / ref.peakRoll));
		}
	}

	// Zero airspeed.
	{
		aero::BodyState still;
		still.position = {0.0f, 500.0f, 0.0f};
		aero::Controls idle, full;
		full.throttle = 1.0f;
		check(allFinite(aero::computeForces(def, still, idle, aero::Environment{}))
		          && allFinite(aero::computeForces(def, still, full, aero::Environment{}))
		          && allFinite(aero::computeForces(def, onWheels(def), idle, groundAt(kSurface))),
		      "V = 0: computeForces is finite in the air (idle and full throttle) and on the wheels");
		check(allFinite(aero::tunnel(def, 0.0f, 0.0f, 0.0f, 1.225f)) && allFinite(aero::tunnel(def, 30.0f, 20.0f, 0.0f, 1.225f)),
		      "V = 0: tunnel coefficients are finite (no 0/0)");
		aero::BodyState falling = still;
		bool finite = true;
		for (int i = 0; i < 5 * 60; ++i)
			finite = finite && allFinite(aero::step(def, falling, full, aero::Environment{}, kDt)) && allFinite(falling);
		check(finite, "V = 0: released from rest at 500 m at full throttle, 5 s of steps stay finite");
		bool foils = true;
		for (const aero::Surface& srf : def.surfaces)
			for (int a = -180; a <= 180; a += 5)
				foils = foils && std::isfinite(srf.foil.cl(glm::radians((float)a))) && std::isfinite(srf.foil.cd(glm::radians((float)a)));
		check(foils, "every trainer airfoil is finite from -180 to 180 deg");
	}
}

// ---------------------------------------------------------------------------
// [AeroFlight adapter] Conventions against the renderer, BLACKBOX actuator lag,
// throttle, reset/freeze, and the idle auto-brake.
// ---------------------------------------------------------------------------
namespace {

// plane_model.cpp orientPlane() lines 104-106, copied: the matrix the renderer draws the plane with.
// The mesh's own axes: nose -Z, up +Y, right wing +X.
glm::mat3 orientPlaneCopy(float yawDeg, float pitchDeg, float rollDeg) {
	glm::mat4 m(1.0f);
	m = glm::rotate(m, glm::radians(-(yawDeg + 90.0f)), glm::vec3(0.0f, 1.0f, 0.0f));
	m = glm::rotate(m, glm::radians(pitchDeg),          glm::vec3(1.0f, 0.0f, 0.0f));
	m = glm::rotate(m, glm::radians(rollDeg),           glm::vec3(0.0f, 0.0f, -1.0f));
	return glm::mat3(m);
}

// Largest gap between the renderer's nose/up/right and the quaternion's body axes.
float axisError(const glm::mat3& m, const glm::quat& q) {
	float e = 0.0f;
	trackMax(e, glm::length(m * glm::vec3(0.0f, 0.0f, -1.0f) - q * kNose));
	trackMax(e, glm::length(m * glm::vec3(0.0f, 1.0f, 0.0f) - q * kUp));
	trackMax(e, glm::length(m * glm::vec3(1.0f, 0.0f, 0.0f) - q * kRight));
	return e;
}

glm::vec3 engineForward(float yawDeg, float pitchDeg) {
	const float y = glm::radians(yawDeg), p = glm::radians(pitchDeg);
	return {std::cos(y) * std::cos(p), std::sin(p), std::sin(y) * std::cos(p)};
}

}  // namespace

void test_aero_flight_adapter() {
	std::printf("[AeroFlight adapter]\n");
	Camera cam({0.0f, 500.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, -90.0f, 0.0f);
	// Level, banked, pitched, inverted-ish, and both nose-vertical gimbal cases.
	const glm::vec3 attitudes[] = {
		{-90, 0, 0}, {0, 0, 0}, {37, 0, 0}, {-90, 20, 0}, {-90, 0, 30}, {45, -15, 40}, {120, 30, -60},
		{-170, 60, 80}, {10, -45, -120}, {-60, 80, 150}, {200, -70, 10}, {30, 90, 0}, {30, -90, 45},
	};

	// aero::orientationFromEuler draws the same plane as the renderer's matrix.
	float helperErr = 0.0f, roundTripErr = 0.0f;
	for (const glm::vec3& a : attitudes) {
		const glm::quat q = aero::orientationFromEuler(a.x, a.y, a.z);
		trackMax(helperErr, axisError(orientPlaneCopy(a.x, a.y, a.z), q));
		const glm::vec3 e = aero::eulerFromOrientation(q, a.x);
		trackMax(roundTripErr, axisError(orientPlaneCopy(e.x, e.y, e.z), q));
	}
	check(helperErr <= 1e-3f, strf("orientationFromEuler matches plane_model's orientPlane axes (max error %.2e)", helperErr));
	check(roundTripErr <= 1e-3f,
	      strf("eulerFromOrientation, fed back through orientPlane, reproduces the quaternion's axes, gimbal cases "
	           "included (max error %.2e)", roundTripErr));
	const glm::quat banked = aero::orientationFromEuler(-90.0f, 0.0f, 30.0f);
	check((banked * kRight).y < 0.0f, "+roll puts the right wing (body +Z) down");

	// The live path: body orientation -> step() -> yaw/pitch/roll fields -> renderer and forward().
	{
		AeroFlight f(cam, {0.0f, 500.0f, 0.0f});
		float drawErr = 0.0f, fwdErr = 0.0f, noseErr = 0.0f;
		for (const glm::vec3& a : attitudes) {
			f.body.orientation = aero::orientationFromEuler(a.x, a.y, a.z);
			f.body.velocity = glm::vec3(0.0f);
			f.body.angularVelocity = glm::vec3(0.0f);
			f.step(1e-4f, FlightInput{});
			trackMax(drawErr, axisError(orientPlaneCopy(f.yaw, f.pitch, f.roll), f.body.orientation));
			trackMax(fwdErr, glm::length(f.forward() - engineForward(f.yaw, f.pitch)));
			trackMax(noseErr, glm::length(f.forward() - f.body.orientation * kNose));
		}
		check(drawErr <= 1e-3f, strf("after step(), yaw/pitch/roll draw the plane at the body's attitude (max error %.2e)", drawErr));
		check(fwdErr <= 1e-3f && noseErr <= 1e-3f,
		      strf("forward() is the quaternion's nose and FlightController's (cos y cos p, sin p, sin y cos p) "
		           "(max error %.2e, %.2e)", noseErr, fwdErr));
	}

	// reset(p): at rest at p, heading -Z, wings level, throttle 0, actuator centred. freeze(): step() is a no-op.
	{
		AeroFlight f(cam, {0.0f, 500.0f, 0.0f});
		f.throttle = 0.7f;
		f.aileronMeasDeg = 5.0f;
		f.body.velocity = {10.0f, 0.0f, 0.0f};
		f.body.angularVelocity = {1.0f, 0.0f, 0.0f};
		const glm::vec3 p{12.0f, 640.0f, -7.0f};
		f.reset(p);
		check(glm::length(f.body.position - p) < 1e-5f && glm::length(f.body.velocity) == 0.0f
		          && glm::length(f.body.angularVelocity) == 0.0f && glm::length(f.forward() - glm::vec3(0, 0, -1)) < 1e-5f
		          && std::fabs((f.body.orientation * kRight).y) < 1e-5f && nearly(f.yaw, -90.0f, 1e-3f)
		          && f.throttle == 0.0f && f.aileronMeasDeg == 0.0f,
		      "reset(p): at rest at p, heading -Z (yaw -90), wings level, throttle 0, aileron centred");

		f.freeze();
		const aero::BodyState before = f.body;
		FlightInput in;
		in.throttleAxis = 1.0f;
		in.rollAxis = 1.0f;
		in.pitchAxis = 1.0f;
		for (int i = 0; i < 30; ++i) f.step(kDt, in);
		check(f.body.position == before.position && f.body.velocity == before.velocity && f.throttle == 0.0f
		          && f.aileronMeasDeg == 0.0f && f.elevatorInput == 0.0f,
		      "frozen: step() changes nothing");
	}

	// Throttle and the BLACKBOX aileron lag match FlightController step for step, at mixed dt, for the healthy
	// and the failing actuator tau. The lag also matches the closed form cmd * (1 - exp(-t / tau)).
	{
		float thrErr = 0.0f, lagErr = 0.0f, closedErr = 0.0f;
		for (float tau : {0.05f, 0.6f}) {
			Camera camA = cam, camB = cam;
			AeroFlight af(camA, {0.0f, 500.0f, 0.0f});
			FlightController fc(camB, {0.0f, 500.0f, 0.0f});
			fc.throttle = 0.0f;
			af.aileronTau = fc.aileronTau = tau;
			// This compares the actuator, so feed it the raw key: bank protection would shape AeroFlight's command
			// once the bank passes 45 deg, and FlightController has none. With protection on, the lag form on the
			// shaped command is checked in [AeroFlight scenarios].
			af.bankLimitDeg = 0.0f;

			// Closed form: from centred, full right held for 9 steps of 1/60.
			for (int i = 0; i < 9; ++i) {
				FlightInput in;
				in.rollAxis = 1.0f;
				af.step(kDt, in);
				fc.step(kDt, in);
			}
			trackMax(closedErr, std::fabs(af.aileronMeasDeg - 20.0f * (1.0f - std::exp(-9.0f * kDt / tau))));

			const float dts[] = {1.0f / 60.0f, 1.0f / 30.0f, 1.0f / 144.0f, 0.1f};
			for (int i = 0; i < 400; ++i) {
				FlightInput in;
				in.rollAxis = (i / 25) % 3 == 0 ? 1.0f : ((i / 25) % 3 == 1 ? -1.0f : 0.5f);
				in.throttleAxis = i < 100 ? 1.0f : (i < 200 ? -1.0f : (i < 300 ? 2.0f : -1.0f));
				if (i == 150) in.throttlePreset = 4;
				const float dt = dts[i % 4];
				af.step(dt, in);
				fc.step(dt, in);
				trackMax(thrErr, std::fabs(af.throttle - fc.throttle));
				trackMax(lagErr, std::fabs(af.aileronMeasDeg - fc.aileronMeasDeg));
			}
		}
		check(thrErr <= 1e-6f, strf("throttle (W/S ramp, shift burn, number-row preset, clamp) matches FlightController (max diff %.2e)", thrErr));
		check(lagErr <= 1e-4f, strf("aileron actuator lag matches FlightController at tau 0.05 and 0.6, mixed dt (max diff %.2e deg)", lagErr));
		check(closedErr <= 1e-3f, strf("aileron lag matches cmd * (1 - exp(-t/tau)) (max error %.2e deg)", closedErr));
	}

	// Idle on the ground: the auto-brake parks it from 30 m/s inside 15 s (speed < 0.5). The threshold:
	// throttle 0.04 brakes, SPACE's 0.05 creep does not.
	{
		AeroFlight f(cam, {0.0f, kSurface + 1.2f, 0.0f}, kSurface);
		for (int i = 0; i < 3 * 60; ++i) f.step(kDt, FlightInput{});
		glm::vec3 dir = f.forward();
		dir.y = 0.0f;
		dir = glm::length(dir) > 1e-6f ? glm::normalize(dir) : glm::vec3(0.0f, 0.0f, -1.0f);
		f.body.velocity = dir * 30.0f;
		for (int i = 0; i < 15 * 60; ++i) f.step(kDt, FlightInput{});
		check(f.onGround() && f.brakeInput == 1.0f && f.speed() < 0.5f,
		      strf("idle on the ground auto-brakes to a park from 30 m/s inside 15 s (onGround %d, brake %.2f, %.3f m/s)",
		           (int)f.onGround(), f.brakeInput, f.speed()));

		f.throttle = 0.04f;
		f.step(kDt, FlightInput{});
		const float brakeBelow = f.brakeInput;
		f.throttle = 0.05f;
		f.step(kDt, FlightInput{});
		const float brakeAt = f.brakeInput;
		check(f.onGround() && brakeBelow == 1.0f && brakeAt == 0.0f,
		      strf("auto-brake on the ground below throttle 0.05, off at 0.05 (brake %.2f at 0.04, %.2f at 0.05)",
		           brakeBelow, brakeAt));
	}
}

// ---------------------------------------------------------------------------
// [AeroFlight scenarios] End to end through AeroFlight::step with FlightInput only, flown by a scripted
// keyboard pilot: every key is -1, 0 or +1, and the elevator goes through builder's slew limiter. The pilot
// has a continuous "brain" (attitude targets) and taps keys toward them. If a check here fails, first rule
// out the pilot (tune it); only a contract-level property (bounce, skid strike, wrong turn sense) is a bug.
// ---------------------------------------------------------------------------
namespace {

float wrap180(float a) {
	while (a > 180.0f) a -= 360.0f;
	while (a < -180.0f) a += 360.0f;
	return a;
}

struct KeyboardPilot {
	float elevatorTrim = 0.0f;  // slow integrator: the pilot learns where the elevator needs to sit

	// Taps the pitch keys so the slewed elevator chases what a pitch-attitude hold wants.
	float pitchKey(const AeroFlight& f, float pitchCmdDeg, float dt) {
		const float err = pitchCmdDeg - f.pitch;
		const float q = glm::degrees(f.body.angularVelocity.z);
		elevatorTrim = std::clamp(elevatorTrim + 0.01f * err * dt, -0.6f, 0.6f);
		const float want = std::clamp(elevatorTrim + 0.06f * err - 0.03f * q, -1.0f, 1.0f);
		const float d = want - f.elevatorInput;
		return d > 0.02f ? 1.0f : (d < -0.02f ? -1.0f : 0.0f);
	}
	// Bang-bang roll keys with a deadband and roll-rate lead.
	float rollKey(const AeroFlight& f, float bankCmdDeg) const {
		const float e = (bankCmdDeg - f.roll) - 0.12f * glm::degrees(f.body.angularVelocity.x);
		return e > 1.5f ? 1.0f : (e < -1.5f ? -1.0f : 0.0f);
	}
};

bool isWheel(const aero::GearLeg& leg) { return leg.steers || leg.brakingFriction > 0.0f; }

// Depth of the deepest wheel (or skid) contact point below the surface; negative = clearance.
float deepestContact(const AeroFlight& f, bool skids, const char** which = nullptr) {
	float deepest = -kInf;
	for (const aero::GearLeg& leg : f.aircraft.gear) {
		if (isWheel(leg) == skids) continue;
		const float depth = f.groundHeight - (f.body.position + f.body.orientation * leg.position).y;
		if (depth > deepest) {
			deepest = depth;
			if (which) *which = leg.name.c_str();
		}
	}
	return deepest;
}

struct Circuit {
	int wheels = 0;
	bool reachedPattern = false, touchedDown = false, stopped = false;
	float turnYawDeg = NAN, turnMeanBank = NAN, turnAltErr = 0.0f;
	float approachLo = kInf, approachHi = -kInf;
	float tdSink = NAN, tdBank = NAN, tdSpeed = NAN, tdTime = NAN;
	float bounce = 0.0f, stopAfter = NAN;
	float skidDepth = -kInf;
	std::string skidName = "-", skidPhase = "-";
	bool finite = true;
	float shapeDiff = 0.0f;  // max |rollCommand - rollAxis| on the ground or under 45 deg of bank
};

// Takeoff from the runway threshold, climb to 150 m AGL, 20 s right turn at 30 deg bank holding altitude,
// roll out, idle descent at about 60 m/s, flare, and let the idle auto-brake stop it.
Circuit flyCircuit() {
	enum Phase { Takeoff, Climb, Level, Turn, Rollout, Descend, Flare, Rollout2, Done };
	const char* names[] = {"takeoff", "climb", "level", "turn", "rollout", "descend", "flare", "landing roll", "done"};
	const float groundY = 30.0f;  // BLACKBOX's GROUND; the CG rests 1.2 m above it
	Camera cam({0.0f, groundY + 1.2f, -95.0f}, {0.0f, 1.0f, 0.0f}, -90.0f, 0.0f);
	AeroFlight f(cam, {0.0f, groundY + 1.2f, -95.0f}, groundY);
	KeyboardPilot pilot;
	Circuit c;
	for (const aero::GearLeg& leg : f.aircraft.gear) c.wheels += isWheel(leg) ? 1 : 0;

	Phase phase = Takeoff;
	float t = 0.0f, phaseT = 0.0f, yawUnwrapped = f.yaw, prevYaw = f.yaw, turnStartYaw = 0.0f, bankSum = 0.0f;
	float prevVy = 0.0f;
	int bankN = 0;
	for (int i = 0; i < 400 * 60 && phase != Done && c.finite; ++i) {
		FlightInput in;
		const float agl = -deepestContact(f, false);  // lowest wheel above the surface
		const float V = f.lastReport.airspeed, vy = f.body.velocity.y;
		if (i == 0) in.throttlePreset = 8;  // key 9: full power
		Phase next = phase;
		switch (phase) {
		case Takeoff:  // pull above 40 m/s, holding about 10 deg of rotation, until airborne
			if (V > 40.0f && f.pitch < 10.0f) in.pitchAxis = 1.0f;
			if (!f.onGround() && agl > 5.0f) next = Climb;
			break;
		case Climb:
			in.pitchAxis = pilot.pitchKey(f, std::clamp(8.0f + 0.5f * (V - 65.0f), agl < 15.0f ? 8.0f : 0.0f, 12.0f), kDt);
			in.rollAxis = pilot.rollKey(f, 0.0f);
			if (agl > 140.0f) { next = Level; in.throttlePreset = 3; }  // key 4: cruise
			c.reachedPattern = next == Level;
			break;
		case Level: case Turn: case Rollout:
			in.pitchAxis = pilot.pitchKey(f, std::clamp(2.0f + 0.15f * (150.0f - agl) - vy, -8.0f, 12.0f), kDt);
			in.rollAxis = pilot.rollKey(f, phase == Turn ? 30.0f : 0.0f);
			if (phase == Turn) {
				c.turnAltErr = std::max(c.turnAltErr, std::fabs(agl - 150.0f));
				bankSum += f.roll;
				++bankN;
			}
			if (phase == Level && phaseT > 10.0f) { next = Turn; turnStartYaw = yawUnwrapped; }
			if (phase == Turn && phaseT > 20.0f) {
				next = Rollout;
				c.turnYawDeg = yawUnwrapped - turnStartYaw;
				c.turnMeanBank = bankSum / bankN;
			}
			if (phase == Rollout && phaseT > 5.0f) { next = Descend; in.throttlePreset = 0; }  // key 1: idle
			break;
		case Descend:  // pitch for 60 m/s, never climbing
			in.pitchAxis = pilot.pitchKey(f, std::clamp(-3.0f + 0.8f * (V - 60.0f), -12.0f, 0.0f), kDt);
			in.rollAxis = pilot.rollKey(f, 0.0f);
			if (agl < 100.0f && agl > 10.0f) { trackMin(c.approachLo, V); trackMax(c.approachHi, V); }
			if (agl < 8.0f) next = Flare;
			break;
		case Flare:  // sink rate proportional to height, wings level
			in.pitchAxis = pilot.pitchKey(f, std::clamp(f.pitch + 2.0f * (-(0.5f + 0.25f * agl) - vy), -5.0f, 12.0f), kDt);
			in.rollAxis = pilot.rollKey(f, 0.0f);
			break;
		case Rollout2:  // hands off, throttle idle: the auto-brake does the rest
			c.bounce = std::max(c.bounce, agl);
			if (f.speed() < 0.5f) { c.stopped = true; c.stopAfter = t - c.tdTime; next = Done; }
			if (t - c.tdTime > 60.0f) next = Done;
			break;
		default:
			break;
		}
		if ((phase == Descend || phase == Flare) && deepestContact(f, false) > 0.0f) {
			next = Rollout2;
			c.touchedDown = true;
			c.tdTime = t;
			c.tdSink = std::max(-prevVy, -vy);
			c.tdBank = f.roll;
			c.tdSpeed = V;
		}

		const bool unprotected = f.onGround() || std::fabs(f.roll) < 45.0f;
		f.step(kDt, in);
		if (unprotected) trackMax(c.shapeDiff, std::fabs(f.rollCommand - in.rollAxis));
		t += kDt;
		phaseT += kDt;
		yawUnwrapped += wrap180(f.yaw - prevYaw);
		prevYaw = f.yaw;
		prevVy = vy;
		c.finite = allFinite(f.body);
		const char* skid = "-";
		const float depth = deepestContact(f, true, &skid);
		if (depth > c.skidDepth) {
			c.skidDepth = depth;
			c.skidName = skid;
			c.skidPhase = names[phase];
		}
		if (next != phase) { phase = next; phaseT = 0.0f; }
	}
	return c;
}

// Start altitude for the 15 s bank holds: high enough that a 60 deg bank, hands-off, can't reach the ground.
const float kRollHoldAlt = 2500.0f;

struct RollRun {
	bool trimOk = false, finite = true, hitGround = false;
	float maxBank = 0.0f;                         // max |bank| over the whole run
	float bankAtRelease = NAN, yawAtRelease = NAN, yawEnd = NAN;
	float rightwardAfter = 0.0f;                  // largest one-step rightward yaw change after the hold
	float maxSpeed = 0.0f, minAGL = kInf;
	float lastLo = kInf, lastHi = -kInf;          // |bank| over the last 5 s of the hold
	float prevPP = NAN;                           // |bank| peak-to-peak over the 5 s before that
	float cmdAfterMin = kInf;                     // rollCommand * key-after, while still banked against it
	float levelAfterS = NAN;                      // seconds of the `after` key until the wings pass level
	float lagErr = 0.0f;                          // actuator vs cmd = rollCommand * max with the exp lag
	float shapeDiff = 0.0f;                       // max |rollCommand - rollAxis|
};

// From trim at 80 m/s at `altitude` over BLACKBOX's ground (30 m), heading -Z: roll key `key` held for holdS,
// then `after` until totalS. Hands off otherwise: elevator 0, throttle at the trim setting.
RollRun flyRollHold(float key, float holdS, float after, float totalS, float tau, float bankLimitDeg, float altitude) {
	Camera cam({0.0f, altitude, 0.0f}, {0.0f, 1.0f, 0.0f}, -90.0f, 0.0f);
	AeroFlight f(cam, {0.0f, altitude, 0.0f}, 30.0f);
	f.aileronTau = tau;
	f.bankLimitDeg = bankLimitDeg;
	const aero::Trim t = aero::trimLevel(f.aircraft, 80.0f, altitude);
	f.body = aero::trimmedState(f.aircraft, t, 80.0f, {0.0f, altitude, 0.0f}, -90.0f);
	f.throttle = t.throttle;
	RollRun r;
	r.trimOk = t.ok;
	float yawUnwrapped = f.yaw, prevYaw = f.yaw, prevLo = kInf, prevHi = -kInf;
	const int holdN = (int)std::lround(holdS * 60.0f), totalN = (int)std::lround(totalS * 60.0f);
	for (int i = 1; i <= totalN; ++i) {
		FlightInput in;
		in.rollAxis = i <= holdN ? key : after;
		const float measBefore = f.aileronMeasDeg, rollBefore = f.roll, yawBefore = yawUnwrapped;
		f.step(kDt, in);
		const float cmd = f.rollCommand * f.maxAileronDeg;
		const float wantMeas = measBefore + (cmd - measBefore) * (1.0f - std::exp(-kDt / tau));
		trackMax(r.lagErr, std::fabs(f.aileronCmdDeg - cmd) + std::fabs(f.aileronMeasDeg - wantMeas));
		trackMax(r.shapeDiff, std::fabs(f.rollCommand - in.rollAxis));
		yawUnwrapped += wrap180(f.yaw - prevYaw);
		prevYaw = f.yaw;
		const float bank = std::fabs(f.roll), ts = i * kDt;
		trackMax(r.maxBank, bank);
		trackMax(r.maxSpeed, f.lastReport.airspeed);
		trackMin(r.minAGL, f.altitudeAGL());
		r.hitGround = r.hitGround || f.onGround();
		r.finite = r.finite && allFinite(f.body);
		if (i == holdN) { r.bankAtRelease = f.roll; r.yawAtRelease = yawUnwrapped; }
		if (i <= holdN && ts > holdS - 5.0f) { trackMin(r.lastLo, bank); trackMax(r.lastHi, bank); }
		if (i <= holdN && ts > holdS - 10.0f && ts <= holdS - 5.0f) { trackMin(prevLo, bank); trackMax(prevHi, bank); }
		if (i > holdN) {
			trackMax(r.rightwardAfter, yawUnwrapped - yawBefore);
			if (after != 0.0f && rollBefore * after < 0.0f) trackMin(r.cmdAfterMin, f.rollCommand * after);
			if (after != 0.0f && std::isnan(r.levelAfterS) && f.roll * after >= 0.0f) r.levelAfterS = (i - holdN) * kDt;
		}
	}
	r.yawEnd = yawUnwrapped;
	r.prevPP = prevHi - prevLo;
	return r;
}

}  // namespace

void test_aero_flight_scenarios() {
	std::printf("[AeroFlight scenarios]\n");
	{
		const Circuit c = flyCircuit();
		check(c.reachedPattern && c.turnYawDeg > 0.0f,
		      strf("circuit: RIGHT key banks right and the aircraft turns right, yaw increasing "
		           "(%+.1f deg in 20 s at a mean bank of %.1f, altitude held within %.1f m)",
		           c.turnYawDeg, c.turnMeanBank, c.turnAltErr));
		check(c.approachLo >= 55.0f && c.approachHi <= 65.0f,
		      strf("circuit: idle approach flown at 55..65 m/s from 100 to 10 m AGL (%.1f..%.1f m/s)", c.approachLo, c.approachHi));
		check(c.touchedDown && c.tdSink < 3.0f && std::fabs(c.tdBank) < 10.0f,
		      strf("circuit: touchdown sink < 3 m/s, wings within 10 deg of level (sink %.2f m/s, bank %+.1f, at %.1f m/s)",
		           c.tdSink, c.tdBank, c.tdSpeed));
		check(c.wheels == 3 && c.touchedDown && c.skidDepth <= 0.0f,
		      strf("circuit: only the %d wheels ever touch, no skid contact takeoff to stop "
		           "(closest skid %s, %.3f m clearance, during %s)",
		           c.wheels, c.skidName.c_str(), -c.skidDepth, c.skidPhase.c_str()));
		check(c.touchedDown && c.bounce <= 2.0f,
		      strf("circuit: no bounce higher than 2 m after first contact (lowest wheel rose to %.2f m)", c.bounce));
		check(c.stopped && c.finite,
		      strf("circuit: throttle idle, the auto-brake stops it (< 0.5 m/s) inside 60 s of touchdown (%.1f s)", c.stopAfter));
		check(c.touchedDown && c.shapeDiff == 0.0f,
		      strf("circuit: bank protection leaves the roll keys alone on the ground and under 45 deg "
		           "(max |rollCommand - key| %.3f)", c.shapeDiff));
	}

	// Bank protection (AeroFlight::bankLimitDeg, 60 by default): a held roll key settles at 60 +-5 deg, release
	// leaves the bank, the opposite key rolls out at full rate, and the actuator lag still runs on the shaped command.
	{
		// 1. LEFT held 2 s from trim at 80 m/s, 500 m, then hands off for 10 s.
		const RollRun r = flyRollHold(-1.0f, 2.0f, 0.0f, 12.0f, 0.05f, 60.0f, 500.0f);
		check(r.trimOk && r.finite && r.maxBank <= 65.0f,
		      strf("bank protection: LEFT held 2 s never passes 65 deg (max %.1f; %.1f at release)", r.maxBank, r.bankAtRelease));
		check(r.trimOk && r.yawEnd < r.yawAtRelease && r.rightwardAfter <= 0.0f && !r.hitGround && r.maxSpeed < 139.0f,
		      strf("LEFT held 2 s then released: heading moves left for 10 s, no ground impact, under Vmax 139 m/s "
		           "(yaw %.1f -> %.1f; lowest %.0f m AGL; max %.1f m/s)", r.yawAtRelease, r.yawEnd, r.minAGL, r.maxSpeed));
	}
	{
		// 2. LEFT held 15 s settles at 55..65 deg with no swing over +-5 deg in the last 5 s; then RIGHT rolls out
		// at full rate: rollCommand exactly +1 while still banked left, wings level inside 1 s.
		const RollRun r = flyRollHold(-1.0f, 15.0f, 1.0f, 16.0f, 0.05f, 60.0f, kRollHoldAlt);
		check(r.trimOk && r.finite && !r.hitGround && r.lastLo >= 55.0f && r.lastHi <= 65.0f && r.lastHi - r.lastLo <= 10.0f,
		      strf("bank protection: LEFT held 15 s settles in 55..65 deg, swing <= +-5 over the last 5 s "
		           "(|bank| %.1f..%.1f over 10..15 s, max %.1f)", r.lastLo, r.lastHi, r.maxBank));
		check(r.trimOk && r.cmdAfterMin >= 1.0f - 1e-6f && r.levelAfterS <= 1.0f,
		      strf("bank protection: the opposite key rolls out at full rate (min rollCommand %.3f while banked left; "
		           "wings level after %.2f s)", r.cmdAfterMin, r.levelAfterS));
		check(r.lagErr <= 1e-4f,
		      strf("bank protection: aileron actuator still lags the shaped command with the exp form "
		           "(cmd = rollCommand * max; max error %.2e deg)", r.lagErr));
	}
	{
		// 3. The same 15 s hold on a failing actuator (tau 0.6): bounded at 75 deg and settled, not diverging.
		const RollRun r = flyRollHold(-1.0f, 15.0f, 0.0f, 15.0f, 0.6f, 60.0f, kRollHoldAlt);
		check(r.trimOk && r.finite && !r.hitGround && r.maxBank <= 75.0f && r.lastLo >= 55.0f && r.lastHi <= 65.0f
		          && r.lastHi - r.lastLo <= r.prevPP + 0.5f,
		      strf("bank protection, failing actuator tau 0.6: LEFT held 15 s stays under 75 deg and settles, no divergence "
		           "(max %.1f; |bank| %.1f..%.1f over 10..15 s, swing %.1f vs %.1f over 5..10 s)",
		           r.maxBank, r.lastLo, r.lastHi, r.lastHi - r.lastLo, r.prevPP));
		check(r.lagErr <= 1e-4f,
		      strf("bank protection, tau 0.6: actuator lags the shaped command with the exp form (max error %.2e deg)", r.lagErr));
	}
	{
		// Loop (review regression): trimmed at 115 m/s, 1500 m, heading -Z, throttle 9, only the pull key for 8 s.
		// Bank protection must not act in a loop. As the nose passes vertical the Euler roll flips to 180, which is
		// not a bank. While the nose is within 30 deg of vertical (pitch >= 60) |rollCommand| stays < 0.05, and the
		// pull must take the nose past +80 deg for that to mean anything.
		Camera cam({0.0f, 1500.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, -90.0f, 0.0f);
		AeroFlight f(cam, {0.0f, 1500.0f, 0.0f}, 30.0f);
		const aero::Trim t = aero::trimLevel(f.aircraft, 115.0f, 1500.0f);
		f.body = aero::trimmedState(f.aircraft, t, 115.0f, {0.0f, 1500.0f, 0.0f}, -90.0f);
		f.throttle = t.throttle;
		float maxPitch = -90.0f, nearVertical = 0.0f, anywhere = 0.0f, windowS = 0.0f;
		for (int i = 1; i <= 8 * 60; ++i) {
			FlightInput in;
			in.pitchAxis = 1.0f;
			if (i == 1) in.throttlePreset = 8;  // key 9
			f.step(kDt, in);
			trackMax(maxPitch, f.pitch);
			trackMax(anywhere, std::fabs(f.rollCommand));
			if (f.pitch >= 60.0f) {
				trackMax(nearVertical, std::fabs(f.rollCommand));
				windowS += kDt;
			}
		}
		check(t.ok && maxPitch > 80.0f && windowS > 0.0f && nearVertical < 0.05f,
		      strf("loop, pull only for 8 s: bank protection stays out while the nose passes vertical, |rollCommand| < 0.05 "
		           "(max %.3f over %.1f s with pitch >= 60; max %.3f anywhere; peak pitch %.1f)",
		           nearVertical, windowS, anywhere, maxPitch));
	}
	{
		// Ground steering sense: rolling at about 10 m/s on BLACKBOX's ground, heading -Z, one key held for 2 s.
		// RIGHT (rollAxis +1, which steers the nosewheel on the ground) and E (yawAxis +1) turn the nose right, so
		// Euler yaw INCREASES, the same sense as the arcade model; LEFT and Q decrease it. The throttle holds speed
		// but never drops under 0.05: holding 10 m/s needs only ~0.045, and below 0.05 the auto-brake would stop it.
		struct Steer { const char* key; float roll, yaw, sign; };
		const Steer keys[] = {{"RIGHT", 1.0f, 0.0f, 1.0f}, {"E", 0.0f, 1.0f, 1.0f}, {"LEFT", -1.0f, 0.0f, -1.0f}, {"Q", 0.0f, -1.0f, -1.0f}};
		for (const Steer& k : keys) {
			Camera cam({0.0f, 31.2f, 0.0f}, {0.0f, 1.0f, 0.0f}, -90.0f, 0.0f);
			AeroFlight f(cam, {0.0f, 31.2f, 0.0f}, 30.0f);
			for (int i = 0; i < 2 * 60; ++i) f.step(kDt, FlightInput{});  // settle on the gear
			f.body.velocity = f.forward() * 10.0f;
			float yawUnwrapped = f.yaw, prevYaw = f.yaw, vLo = kInf, vHi = -kInf;
			bool grounded = true;
			for (int i = 0; i < 2 * 60; ++i) {
				f.throttle = std::clamp(0.06f + 0.1f * (10.0f - f.speed()), 0.05f, 1.0f);
				FlightInput in;
				in.rollAxis = k.roll;
				in.yawAxis = k.yaw;
				f.step(kDt, in);
				yawUnwrapped += wrap180(f.yaw - prevYaw);
				prevYaw = f.yaw;
				grounded = grounded && f.onGround();
				trackMin(vLo, f.speed());
				trackMax(vHi, f.speed());
			}
			const float turned = yawUnwrapped - (-90.0f);
			check(grounded && vLo > 5.0f && turned * k.sign > 0.0f,
			      strf("ground steering: %s held 2 s at ~10 m/s %s yaw (%+.1f deg; %.1f..%.1f m/s, on the wheels throughout: %s)",
			           k.key, k.sign > 0.0f ? "increases" : "decreases", turned, vLo, vHi, grounded ? "yes" : "no"));
		}
	}
	{
		// 4. bankLimitDeg = 0 switches it off: the key goes straight through and a 2 s hold passes 90 deg.
		const RollRun r = flyRollHold(-1.0f, 2.0f, 0.0f, 2.0f, 0.05f, 0.0f, 500.0f);
		check(r.trimOk && r.maxBank > 90.0f && r.shapeDiff == 0.0f,
		      strf("bankLimitDeg = 0 turns protection off: rollCommand == rollAxis, a 2 s hold passes 90 deg "
		           "(max bank %.1f, max |rollCommand - key| %.3f)", r.maxBank, r.shapeDiff));
	}
}

// ---------------------------------------------------------------------------
// [physics laws] The model against textbook mechanics rather than tuning targets. aero:: directly, wind 0
// and the ground far below unless noted, dt = 1/60 per call (the model substeps at 1/240 s). A failure here
// is reported to leader and physicist with its numbers; the bounds are never tuned to pass.
// ---------------------------------------------------------------------------
namespace {

const double kStdG = 9.80665;  // standard gravity

// Translational kinetic + potential + rotational kinetic energy (principal axes), in double.
double mechanicalEnergy(const aero::AircraftDef& def, const aero::BodyState& s) {
	const glm::dvec3 v(s.velocity), w(s.angularVelocity), I(def.inertia);
	return 0.5 * def.mass * glm::dot(v, v) + def.mass * kStdG * s.position.y + 0.5 * glm::dot(I * w, w);
}

// An aircraft with nothing but mass and inertia: no surfaces, no gear, no thrust.
aero::AircraftDef bareBody() {
	aero::AircraftDef def;
	def.mass = 2400.0f;
	def.inertia = aero::AircraftDef::trainer().inertia;
	def.surfaces.clear();
	def.gear.clear();
	def.maxThrust = 0.0f;
	return def;
}

struct BodyHistory {
	std::vector<float> alpha, beta, airspeed;
	std::vector<glm::vec3> omega;
};

// From trim at 80 m/s, 1000 m, heading yawDeg: 10 s of mixed aileron, elevator and rudder inputs.
BodyHistory flyManoeuvre(const aero::AircraftDef& def, float yawDeg) {
	const aero::Trim t = aero::trimLevel(def, 80.0f, 1000.0f);
	aero::BodyState s = aero::trimmedState(def, t, 80.0f, {0.0f, 1000.0f, 0.0f}, yawDeg);
	BodyHistory h;
	for (int i = 0; i < 10 * 60; ++i) {
		const float ts = i * kDt;
		aero::Controls c = controlsFor(t);
		c.aileron = ts < 1.0f ? 0.5f : (ts < 2.0f ? -0.3f : 0.0f);
		c.elevator = t.elevator + (ts > 3.0f && ts < 4.5f ? 0.3f : 0.0f);
		c.rudder = ts > 5.0f && ts < 6.0f ? 0.4f : (ts > 7.0f && ts < 7.5f ? -0.6f : 0.0f);
		const aero::ForceReport r = aero::step(def, s, c, aero::Environment{}, kDt);
		h.alpha.push_back(r.alphaDeg);
		h.beta.push_back(r.betaDeg);
		h.airspeed.push_back(r.airspeed);
		h.omega.push_back(s.angularVelocity);
	}
	return h;
}

}  // namespace

void test_physics_laws() {
	std::printf("[physics laws]\n");
	const aero::AircraftDef trainer = aero::AircraftDef::trainer();
	const float W = trainer.mass * (float)kStdG;

	// 1. Free fall: no forces but gravity, 3 s. The integrator is semi-implicit Euler (v += a h, then x += v h) on
	// purpose: it is symplectic, so the undamped gear springs keep their energy (leader's ruling). Its velocity is
	// exact under constant acceleration, and its position is first order: over n substeps
	// dy = -g t^2/2 (1 + 1/n). So the checks pin the method down instead of a fixed bound:
	//   vy exact (<= 0.01%); the dy error equals the predicted -g t^2 / (2n) within 2%; and doubling n halves it.
	// The model substeps at 1/240 s or finer, equal steps per call: frame dt 1/60 gives n = 720. Halving the FRAME
	// dt to 1/120 would not change n (still 1/240 substeps), so the convergence run uses dt 1/480: one 1/480 s
	// substep per call, n = 1440.
	{
		const aero::AircraftDef def = bareBody();
		const double t = 3.0, exactDy = -0.5 * kStdG * t * t, exactVy = -kStdG * t;
		struct Fall { double vyErr, dyErr, predicted; int n; };
		auto fall = [&](int callsPerSecond) {
			aero::BodyState s;  // at the origin, at rest; the ground is far below
			const float dt = 1.0f / callsPerSecond;
			const int perCall = std::max(1, (int)std::ceil(dt * 240.0f - 1e-4f));
			for (int i = 0; i < 3 * callsPerSecond; ++i) aero::step(def, s, aero::Controls{}, aero::Environment{}, dt);
			const int n = 3 * callsPerSecond * perCall;
			return Fall{s.velocity.y / exactVy - 1.0, s.position.y - exactDy, -0.5 * kStdG * t * t / n, n};
		};
		const Fall a = fall(60), b = fall(480);
		check(std::fabs(a.vyErr) <= 1e-4 && std::fabs(b.vyErr) <= 1e-4,
		      strf("free fall: vy = -g t exactly after 3 s, within 0.01%% (%+.5f%% at n %d, %+.5f%% at n %d)",
		           100.0 * a.vyErr, a.n, 100.0 * b.vyErr, b.n));
		check(std::fabs(a.dyErr / a.predicted - 1.0) <= 0.02,
		      strf("free fall: dy error = the first-order truncation -g t^2 / (2n) within 2%% (%.5f vs %.5f m at n %d)",
		           a.dyErr, a.predicted, a.n));
		const double ratio = a.dyErr / b.dyErr;
		check(ratio >= 1.9 && ratio <= 2.1,
		      strf("free fall: first-order convergence, doubling n halves the dy error (ratio %.4f, n %d -> %d; "
		           "%.5f -> %.5f m)", ratio, a.n, b.n, a.dyErr, b.dyErr));
	}

	// 2. Lift does no work. The trainer with every drag term zeroed and no thrust: lift is perpendicular to each
	// surface's local flow, so kinetic + potential + rotational energy is conserved through 30 s of control
	// inputs that stay below the stall. Drift is measured against the initial kinetic energy (1/2 m V0^2), not
	// the total, so the arbitrary height datum can't hide it; < 1%. No surface may stall (the flat plate drags).
	{
		aero::AircraftDef def = trainer;
		for (aero::Surface& srf : def.surfaces) { srf.foil.cd0 = 0.0f; srf.foil.inducedK = 0.0f; }
		def.maxThrust = 0.0f;
		const aero::Trim t = aero::trimLevel(trainer, 80.0f, 2000.0f);
		aero::BodyState s = aero::trimmedState(def, t, 80.0f, {0.0f, 2000.0f, 0.0f}, 0.0f);
		const double e0 = mechanicalEnergy(def, s), ke0 = 0.5 * def.mass * 80.0 * 80.0;
		double drift = 0.0;
		bool stalled = false;
		float maxAlpha = 0.0f;
		for (int i = 0; i < 30 * 60; ++i) {
			const float ts = i * kDt;
			aero::Controls c;
			c.elevator = t.elevator + 0.15f * std::sin(2.0f * 3.14159265f * ts / 7.0f);
			c.aileron = 0.3f * std::sin(2.0f * 3.14159265f * ts / 5.0f);
			c.rudder = 0.3f * std::sin(2.0f * 3.14159265f * ts / 3.0f);
			const aero::ForceReport r = aero::step(def, s, c, aero::Environment{}, kDt);
			for (size_t k = 0; k < r.surfaces.size(); ++k) {
				stalled = stalled || r.surfaces[k].stalled;
				if (def.surfaces[k].foil.clAlpha > 0.0f) trackMax(maxAlpha, std::fabs(r.surfaces[k].alphaDeg));
			}
			drift = std::max(drift, std::fabs(mechanicalEnergy(def, s) - e0));
		}
		check(t.ok && !stalled && drift < 0.01 * ke0,
		      strf("lift does no work: drag-free, thrust-free trainer conserves 1/2mv^2 + mgh + 1/2 w.Iw over 30 s of "
		           "inputs, drift < 1%% of 1/2 m V0^2 (max drift %.3f%% = %.0f J; %.4f%% of the total; stalled %d, "
		           "max |alpha| %.1f deg)", 100.0 * drift / ke0, drift, 100.0 * drift / e0, (int)stalled, maxAlpha));
	}

	// 3. Torque-free rigid body: the trainer's inertia spun at w0 = (1.0, 0.3, 2.0) rad/s with nothing acting
	// but gravity at the CG. Over 20 s the world angular momentum R (I w) and 1/2 w.Iw stay within 0.1% (leader's
	// ruling: the world-frame-L integrator holds ~0.01%; the old body-frame explicit Euler drifted 0.87% / 1.81%).
	{
		const aero::AircraftDef def = bareBody();
		aero::BodyState s;
		s.orientation = aero::orientationFromEuler(20.0f, 10.0f, 5.0f);
		s.angularVelocity = {1.0f, 0.3f, 2.0f};
		const glm::dvec3 I(def.inertia);
		auto momentum = [&](const aero::BodyState& b) { return glm::dvec3(b.orientation * glm::vec3(I * glm::dvec3(b.angularVelocity))); };
		auto rotKE = [&](const aero::BodyState& b) { const glm::dvec3 w(b.angularVelocity); return 0.5 * glm::dot(I * w, w); };
		const glm::dvec3 L0 = momentum(s);
		const double k0 = rotKE(s);
		double lErr = 0.0, kErr = 0.0;
		for (int i = 0; i < 20 * 60; ++i) {
			aero::step(def, s, aero::Controls{}, aero::Environment{}, kDt);
			lErr = std::max(lErr, glm::length(momentum(s) - L0) / glm::length(L0));
			kErr = std::max(kErr, std::fabs(rotKE(s) - k0) / k0);
		}
		check(lErr < 0.001, strf("torque-free body: world angular momentum conserved within 0.1%% over 20 s (max |dL|/|L0| %.4f%%)", 100.0 * lErr));
		check(kErr < 0.001, strf("torque-free body: rotational kinetic energy conserved within 0.1%% over 20 s (max %.4f%%)", 100.0 * kErr));
	}

	// 4. Level turn: trainer at 80 m/s, 1000 m, 30 deg bank, altitude held by the elevator, speed by the throttle,
	// sideslip nulled by the rudder (a closed-loop pilot on aero::step). Over the steady 30..60 s the turn rate is
	// g tan(phi) / V within 10% and the load factor 1 / cos(phi) within 5%, using the bank and speed flown.
	{
		const aero::Trim t = aero::trimLevel(trainer, 80.0f, 1000.0f);
		aero::BodyState s = aero::trimmedState(trainer, t, 80.0f, {0.0f, 1000.0f, 0.0f}, 0.0f);
		aero::Controls c = controlsFor(t);
		aero::ForceReport r = aero::computeForces(trainer, s, c, aero::Environment{});
		float hInt = 0.0f, vInt = 0.0f, prevHeading = std::atan2(s.velocity.z, s.velocity.x), headingAt30 = 0.0f;
		double turned = 0.0, bankSum = 0.0, vSum = 0.0, nSum = 0.0, altDev = 0.0;
		int n = 0;
		for (int i = 1; i <= 60 * 60; ++i) {
			const float phi = bankDeg(s);
			c.aileron = std::clamp(0.04f * (30.0f - phi) - 0.01f * glm::degrees(s.angularVelocity.x), -1.0f, 1.0f);
			const float hErr = 1000.0f - s.position.y;
			hInt += hErr * kDt;
			c.elevator = std::clamp(t.elevator + 0.004f * hErr - 0.02f * s.velocity.y + 0.0008f * hInt
			                            - 0.1f * s.angularVelocity.z, -1.0f, 1.0f);
			const float vErr = 80.0f - r.airspeed;
			vInt += vErr * kDt;
			c.throttle = std::clamp(t.throttle + 0.05f * vErr + 0.01f * vInt, 0.0f, 1.0f);
			c.rudder = std::clamp(0.1f * r.betaDeg, -1.0f, 1.0f);
			r = aero::step(trainer, s, c, aero::Environment{}, kDt);
			const float heading = std::atan2(s.velocity.z, s.velocity.x);
			turned += wrap180(glm::degrees(heading - prevHeading));
			prevHeading = heading;
			if (i == 30 * 60) headingAt30 = (float)turned;
			if (i > 30 * 60) {
				bankSum += bankDeg(s);
				vSum += r.airspeed;
				nSum += glm::length(r.force - r.gravity) / W;
				altDev = std::max(altDev, (double)std::fabs(s.position.y - 1000.0f));
				++n;
			}
		}
		const double phi = bankSum / n, V = vSum / n, nLoad = nSum / n;
		const double rate = (turned - headingAt30) / 30.0;
		const double wantRate = glm::degrees(kStdG * std::tan(glm::radians(phi)) / V), wantN = 1.0 / std::cos(glm::radians(phi));
		const bool held = std::fabs(phi - 30.0) < 1.0 && std::fabs(V - 80.0) < 1.0 && altDev < 10.0;
		check(held && std::fabs(rate / wantRate - 1.0) < 0.10,
		      strf("level turn: turn rate = g tan(phi)/V within 10%% (%.3f vs %.3f deg/s at bank %.2f, %.2f m/s; nominal 4.05; "
		           "altitude within %.1f m)", rate, wantRate, phi, V, altDev));
		check(held && std::fabs(nLoad / wantN - 1.0) < 0.05,
		      strf("level turn: load factor = 1/cos(phi) within 5%% (%.4f vs %.4f)", nLoad, wantN));
	}

	// 5. Galilean invariance: flying at v + w through wind w is flying at v through still air. Aerodynamic force
	// (everything but gravity) and torque agree within 1e-4 relative, airborne, controls deflected, rotating.
	{
		aero::BodyState still;
		still.position = {0.0f, 1500.0f, 0.0f};
		still.orientation = aero::orientationFromEuler(20.0f, 5.0f, -15.0f);
		still.velocity = {60.0f, -4.0f, 25.0f};
		still.angularVelocity = {0.3f, -0.1f, 0.2f};
		aero::Controls c;
		c.throttle = 0.6f;
		c.aileron = 0.3f;
		c.elevator = -0.2f;
		c.rudder = 0.4f;
		const glm::vec3 wind{12.0f, 3.0f, -8.0f};
		aero::BodyState moving = still;
		moving.velocity += wind;
		aero::Environment windy;
		windy.wind = wind;
		const aero::ForceReport a = aero::computeForces(trainer, still, c, aero::Environment{});
		const aero::ForceReport b = aero::computeForces(trainer, moving, c, windy);
		const glm::vec3 fa = a.force - a.gravity, fb = b.force - b.gravity;
		const float fErr = glm::length(fb - fa) / glm::length(fa), tErr = glm::length(b.torque - a.torque) / glm::length(a.torque);
		check(fErr < 1e-4f && tErr < 1e-4f && !a.onGround,
		      strf("Galilean invariance: velocity v+w in wind w = velocity v in still air (force %.2e, torque %.2e relative; "
		           "|F| %.0f N, |tau| %.0f N m)", fErr, tErr, glm::length(fa), glm::length(a.torque)));
	}

	// 6. Rotational invariance: the same 10 s manoeuvre started at yaw -90 and at yaw 30 gives the same body-frame
	// history (alpha, beta in deg, omega in rad/s, airspeed in m/s) within 1e-3.
	{
		const BodyHistory a = flyManoeuvre(trainer, -90.0f), b = flyManoeuvre(trainer, 30.0f);
		float worst = 0.0f;
		for (size_t i = 0; i < a.alpha.size(); ++i) {
			trackMax(worst, std::fabs(a.alpha[i] - b.alpha[i]));
			trackMax(worst, std::fabs(a.beta[i] - b.beta[i]));
			trackMax(worst, std::fabs(a.airspeed[i] - b.airspeed[i]));
			trackMax(worst, glm::length(a.omega[i] - b.omega[i]));
		}
		check(worst <= 1e-3f, strf("rotational invariance: yaw -90 and yaw 30 fly identical body-frame histories for 10 s "
		                           "(max difference %.2e)", worst));
	}

	// 7. Mirror symmetry: full LEFT and full RIGHT aileron from trim at 80 m/s, 1000 m, for 2 s. Roll and yaw rates
	// are equal and opposite, pitch rate equal, within 1% of each rate's peak.
	{
		const aero::Trim t = aero::trimLevel(trainer, 80.0f, 1000.0f);
		aero::BodyState left = aero::trimmedState(trainer, t, 80.0f, {0.0f, 1000.0f, 0.0f}, 0.0f), right = left;
		aero::Controls cl = controlsFor(t), cr = controlsFor(t);
		cl.aileron = -1.0f;
		cr.aileron = 1.0f;
		float pPeak = 0.0f, rPeak = 0.0f, qPeak = 0.0f, pErr = 0.0f, rErr = 0.0f, qErr = 0.0f;
		for (int i = 0; i < 2 * 60; ++i) {
			aero::step(trainer, left, cl, aero::Environment{}, kDt);
			aero::step(trainer, right, cr, aero::Environment{}, kDt);
			const glm::vec3 wl = left.angularVelocity, wr = right.angularVelocity;
			trackMax(pPeak, std::fabs(wr.x));
			trackMax(rPeak, std::fabs(wr.y));
			trackMax(qPeak, std::fabs(wr.z));
			trackMax(pErr, std::fabs(wl.x + wr.x));
			trackMax(rErr, std::fabs(wl.y + wr.y));
			trackMax(qErr, std::fabs(wl.z - wr.z));
		}
		check(t.ok && pErr <= 0.01f * pPeak && rErr <= 0.01f * rPeak && qErr <= 0.01f * std::max(qPeak, 1e-3f),
		      strf("mirror symmetry: full LEFT vs RIGHT aileron, roll and yaw rates equal and opposite, pitch equal, within 1%% "
		           "(roll %.2e of %.3f, yaw %.2e of %.3f, pitch %.2e of %.3f rad/s)", pErr, pPeak, rErr, rPeak, qErr, qPeak));
	}

	// 9. Inertia is realizable (review regression): for any real mass distribution each principal moment is at most
	// the sum of the other two (equality only for a flat lamina). The trainer once had 4500 + 5000 < 11000.
	{
		const glm::vec3 I = trainer.inertia;
		check(I.x <= I.y + I.z && I.y <= I.x + I.z && I.z <= I.x + I.y,
		      strf("inertia is realizable: each principal moment <= the sum of the other two "
		           "(roll %.0f, yaw %.0f, pitch %.0f kg m^2)", I.x, I.y, I.z));
	}

	// 8. Static gear equilibrium: parked and settled for 5 s, the gear's vertical force carries the weight within
	// 0.5% and the net torque about the CG is under 1% of W x 1 m.
	{
		aero::BodyState s = parked(trainer);
		aero::Controls c;
		c.brake = 1.0f;
		for (int i = 0; i < 2 * 60; ++i) aero::step(trainer, s, c, groundAt(kSurface), kDt);
		const aero::ForceReport r = aero::computeForces(trainer, s, c, groundAt(kSurface));
		const float nErr = r.gear.y / W - 1.0f, tau = glm::length(r.torque);
		check(r.onGround && std::fabs(nErr) < 0.005f && tau < 0.01f * W,
		      strf("static gear equilibrium: gear normal force = W within 0.5%%, |torque| < 1%% of W x 1 m "
		           "(%.1f vs %.1f N, %+.3f%%; |tau| %.1f N m, limit %.1f; pitch %.1f N m)",
		           r.gear.y, W, 100.0f * nErr, tau, 0.01f * W, r.torque.z));
	}
}

int main() {
	std::printf("Running vecEngine unit tests...\n\n");

	test_heightAt_deterministic();
	test_heightAt_varies();
	test_frustum_culling();
	test_camera_basis_vectors();
	test_holds_parsing();
	test_obj_parser();
	test_ground_model();
	test_aero_atmosphere();
	test_aero_airfoil();
	test_aero_tunnel();
	test_aero_trainer_targets();
	test_aero_glide();
	test_aero_robustness();
	test_aero_flight_adapter();
	test_aero_flight_scenarios();
	test_physics_laws();

	std::printf("\n%d/%d checks passed\n", totalChecks - failedChecks, totalChecks);
	return failedChecks == 0 ? 0 : 1;
}
