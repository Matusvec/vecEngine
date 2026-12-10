// Wind tunnel: holds the aircraft fixed in a free stream and sweeps angle of attack (aero::tunnel).
// Headless, no GL: links only src/aero.cpp, so tests and CI can run it.
//
//   windtunnel [--speed M/S] [--alt M] [--csv]
//     --speed  free-stream airspeed, default 80 m/s
//     --alt    altitude for air density (ISA) and the trim table, default 0 m
//     --csv    print only the sweep as CSV (alpha_deg,CL,CD,L_D,Cm), for scripts and tests
//
// Sweeps alpha -10..25 deg at beta 0, controls neutral. Then: stall alpha, CLmax, max L/D,
// 1 g stall speed, and aero::trimLevel at 60/80/100 m/s.
#include "physics/aero.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace {
constexpr float ALPHA_MIN = -10.0f, ALPHA_MAX = 25.0f;
constexpr float TABLE_STEP = 1.0f;     // rows printed
constexpr float SUMMARY_STEP = 0.1f;   // resolution of the stall / max L/D search
constexpr float GRAVITY = 9.81f;

void usage() {
	std::fprintf(stderr, "usage: windtunnel [--speed M/S] [--alt M] [--csv]\n");
}

bool parseFloat(const char* text, float& out) {
	char* end = nullptr;
	out = std::strtof(text, &end);
	return end != text && *end == '\0' && std::isfinite(out);
}

float liftToDrag(const aero::Coefficients& c) {
	return c.CD > 1e-9f ? c.CL / c.CD : 0.0f;
}
}  // namespace

int main(int argc, char** argv) {
	float speed = 80.0f, altitude = 0.0f;
	bool csv = false;
	for (int i = 1; i < argc; ++i) {
		if (std::strcmp(argv[i], "--csv") == 0) {
			csv = true;
		} else if ((std::strcmp(argv[i], "--speed") == 0 || std::strcmp(argv[i], "--alt") == 0) && i + 1 < argc) {
			float& target = argv[i][2] == 's' ? speed : altitude;
			if (!parseFloat(argv[i + 1], target)) {
				std::fprintf(stderr, "windtunnel: %s needs a number, got '%s'\n", argv[i], argv[i + 1]);
				return 2;
			}
			++i;
		} else {
			usage();
			return std::strcmp(argv[i], "--help") == 0 || std::strcmp(argv[i], "-h") == 0 ? 0 : 2;
		}
	}
	if (speed <= 0.0f) {
		std::fprintf(stderr, "windtunnel: --speed must be > 0\n");
		return 2;
	}

	const aero::AircraftDef def = aero::AircraftDef::trainer();
	const float rho = aero::airDensity(altitude);
	const int rows = (int)std::lround((ALPHA_MAX - ALPHA_MIN) / TABLE_STEP);

	if (csv) {
		std::printf("alpha_deg,CL,CD,L_D,Cm\n");
		for (int i = 0; i <= rows; ++i) {
			float alpha = ALPHA_MIN + TABLE_STEP * i;
			aero::Coefficients c = aero::tunnel(def, alpha, 0.0f, speed, rho);
			std::printf("%.1f,%.5f,%.5f,%.4f,%.5f\n", alpha, c.CL, c.CD, liftToDrag(c), c.Cm);
		}
		return 0;
	}

	const float area = aero::referenceArea(def);
	std::printf("Wind tunnel: %s\n", def.name.empty() ? "(unnamed aircraft)" : def.name.c_str());
	std::printf("  airspeed %.1f m/s, altitude %.0f m, rho %.4f kg/m^3, wing area %.2f m^2, mass %.0f kg\n\n",
	            speed, altitude, rho, area, def.mass);
	std::printf("  alpha      CL       CD      L/D       Cm\n");
	for (int i = 0; i <= rows; ++i) {
		float alpha = ALPHA_MIN + TABLE_STEP * i;
		aero::Coefficients c = aero::tunnel(def, alpha, 0.0f, speed, rho);
		std::printf("  %5.1f  %7.4f  %7.4f  %7.2f  %7.4f\n", alpha, c.CL, c.CD, liftToDrag(c), c.Cm);
	}

	// Fine sweep for the summary.
	float clMax = -1e30f, clMaxAlpha = ALPHA_MIN, bestLD = -1e30f, bestLDAlpha = ALPHA_MIN;
	const int fine = (int)std::lround((ALPHA_MAX - ALPHA_MIN) / SUMMARY_STEP);
	for (int i = 0; i <= fine; ++i) {
		float alpha = ALPHA_MIN + SUMMARY_STEP * i;
		aero::Coefficients c = aero::tunnel(def, alpha, 0.0f, speed, rho);
		if (c.CL > clMax) { clMax = c.CL; clMaxAlpha = alpha; }
		float ld = liftToDrag(c);
		if (ld > bestLD) { bestLD = ld; bestLDAlpha = alpha; }
	}

	std::printf("\nSummary\n");
	if (clMax <= 0.0f) {
		std::printf("  no positive lift anywhere in the sweep (is src/aero.cpp still the stub?)\n");
	} else {
		bool peakInside = clMaxAlpha < ALPHA_MAX - SUMMARY_STEP * 0.5f;
		if (peakInside) std::printf("  stall alpha      %5.1f deg   (CL peak)\n", clMaxAlpha);
		else            std::printf("  stall alpha      > %.0f deg  (CL still rising at the end of the sweep)\n", ALPHA_MAX);
		std::printf("  CLmax            %6.3f\n", clMax);
		std::printf("  max L/D          %6.2f @ %.1f deg\n", bestLD, bestLDAlpha);
		if (area > 0.0f)
			std::printf("  1 g stall speed  %5.1f m/s   (sqrt(2 m g / (rho S CLmax)) at this altitude)\n",
			            std::sqrt(2.0f * def.mass * GRAVITY / (rho * area * clMax)));
	}

	std::printf("\nLevel trim at %.0f m\n", altitude);
	for (float v : {60.0f, 80.0f, 100.0f}) {
		aero::Trim t = aero::trimLevel(def, v, altitude);
		if (t.ok)
			std::printf("  %5.0f m/s  alpha %5.2f deg  elevator %+6.3f  throttle %5.3f\n", v, t.alphaDeg, t.elevator, t.throttle);
		else
			std::printf("  %5.0f m/s  no trim (beyond full throttle or control travel)\n", v);
	}
	return 0;
}
