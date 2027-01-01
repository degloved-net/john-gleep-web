#include "sin_cos.h"

#include <cmath>
#include <cstdint>
#include <cstring>

static constexpr double HALF_PI_HIGH = 0x1.921fb54442dp0;
static constexpr double HALF_PI_LOW = 0x1.8p-48;
static constexpr double TURN_SCALE = 0x1.45f306dc9c883p+23;

static constexpr double C1 = -0x1.ffffffd0c621cp-2;
static constexpr double C2 = 0x1.55553e1068f19p-5;
static constexpr double C3 = -0x1.6c087e89a359dp-10;
static constexpr double C4 = 0x1.99343027bf8c3p-16;
static constexpr double S1 = -0x1.555545995a603p-3;
static constexpr double S2 = 0x1.1107605230bc4p-7;
static constexpr double S3 = -0x1.994eb3774cf24p-13;

static constexpr uint32_t INVERSE_PI[] = {
	0xa2, 0xa2f9, 0xa2f983, 0xa2f9836e, 0xf9836e4e, 0x836e4e44, 0x6e4e4415, 0x4e441529,
	0x441529fc, 0x1529fc27, 0x29fc2757, 0xfc2757d1, 0x2757d1f5, 0x57d1f534, 0xd1f534dd, 0xf534ddc0,
	0x34ddc0db, 0xddc0db62, 0xc0db6295, 0xdb629599, 0x6295993c, 0x95993c43, 0x993c4390, 0x3c439041
};

static double reduce_large(float angle, int &quarter) {
	uint32_t bits;
	memcpy(&bits, &angle, sizeof(bits));
	const uint32_t *words = &INVERSE_PI[bits >> 26 & 15];
	const uint32_t mantissa = ((bits & 0xffffff) | 0x800000) << (bits >> 23 & 7);
	const uint64_t low = (uint64_t)mantissa * words[8] >> 32;
	const uint64_t product = (((uint64_t)(mantissa * words[0]) << 32) | low) + (uint64_t)mantissa * words[4];
	const uint64_t rounded = (product + (1ull << 61)) >> 62;
	quarter = (int)rounded;
	const double rest = (double)(int64_t)(product - (rounded << 62)) * 0x1.921fb54442d18p-62;
	return angle < 0.0f ? -rest : rest;
}

void sin_cos(float angle, float &sine, float &cosine) {
	const float size = std::fabs(angle);
	if (size < 0x1p-12f) {
		sine = angle;
		cosine = 1.0f;
		return;
	}
	double x = angle;
	int quarter = 0;
	if (size >= 0.75f) {
		if (size < 120.0f) {
			quarter = ((int32_t)(x * TURN_SCALE) + 0x800000) >> 24;
			x = x - quarter * HALF_PI_HIGH - quarter * HALF_PI_LOW;
		} else if (std::isfinite(angle)) {
			x = reduce_large(angle, quarter);
			quarter = angle < 0.0f ? -quarter : quarter;
		} else {
			sine = cosine = NAN;
			return;
		}
	}
	const double x2 = x * x;
	const double x3 = x2 * x;
	const double x4 = x2 * x2;
	const float s = x + x3 * S1 + x3 * x2 * (S2 + x2 * S3);
	const float c = 1.0 + x2 * C1 + x4 * C2 + x4 * x2 * (C3 + x2 * C4);
	switch (quarter & 3) {
		case 0:
			sine = s;
			cosine = c;
			break;
		case 1:
			sine = c;
			cosine = -s;
			break;
		case 2:
			sine = -s;
			cosine = -c;
			break;
		default:
			sine = -c;
			cosine = s;
	}
}
