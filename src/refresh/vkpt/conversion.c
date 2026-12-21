/*
Copyright (C) 2019, NVIDIA CORPORATION. All rights reserved.

This program is free software; you can redistribute it and/or modify
it under the terms of the GNU General Public License as published by
the Free Software Foundation; either version 2 of the License, or
(at your option) any later version.

This program is distributed in the hope that it will be useful,
but WITHOUT ANY WARRANTY; without even the implied warranty of
MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
GNU General Public License for more details.

You should have received a copy of the GNU General Public License along
with this program; if not, write to the Free Software Foundation, Inc.,
51 Franklin Street, Fifth Floor, Boston, MA 02110-1301 USA.
*/

#include "conversion.h"

#include <math.h>

void packHalf4x16(uint32_t* half, float* vec4)
{
	half[0] = floatToHalf(vec4[0]) | (floatToHalf(vec4[1]) << 16);
	half[1] = floatToHalf(vec4[2]) | (floatToHalf(vec4[3]) << 16);
}

/* SMPTE ST 2084 constants; see PQ_M1..PQ_MAX_NITS in shader/utils.glsl */
#define PQ_M1		0.1593017578125f	/* 2610 / 16384 */
#define PQ_M2		78.84375f		/* 2523 / 4096 * 128 */
#define PQ_C1		0.8359375f		/* 3424 / 4096 */
#define PQ_C2		18.8515625f		/* 2413 / 4096 * 32 */
#define PQ_C3		18.6875f		/* 2392 / 4096 * 32 */
#define PQ_MAX_NITS	10000.0f

float pq_eotf(float e)
{
	e = fminf(fmaxf(e, 0.0f), 1.0f);
	float ep = powf(e, 1.0f / PQ_M2);
	float l = fmaxf(ep - PQ_C1, 0.0f) / fmaxf(PQ_C2 - PQ_C3 * ep, 1e-10f);
	return powf(l, 1.0f / PQ_M1) * PQ_MAX_NITS;
}
