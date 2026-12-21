/*
Copyright (C) 2018 Christoph Schied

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

// ========================================================================== //
// Pixel shader for UI rendering.
// ========================================================================== //

#version 450
#extension GL_GOOGLE_include_directive    : enable
#extension GL_ARB_separate_shader_objects : enable
#extension GL_EXT_nonuniform_qualifier    : enable

// 0 = SDR (sRGB swapchain), 1 = HDR scRGB (extended linear),
// 2 = HDR10 (Rec.2020 primaries + ST 2084 PQ transfer function)
layout(constant_id = 0) const uint spec_tone_mapping_hdr = 0;

#define GLOBAL_TEXTURES_DESC_SET_IDX 1
#include "global_textures.h"

#include "utils.glsl"

layout(set = 2, binding = 2, std140) uniform UBO {
	float hdr_color_scale;
	float tm_hdr_saturation_scale;
};

layout(location = 0) in vec4 color;
layout(location = 1) in flat uint tex_id;
layout(location = 2) in vec2 tex_coord;

layout(location = 0) out vec4 outColor;

void
main()
{
	vec4 c = color;
	if(tex_id != ~0u) {
		vec2 tc = tex_coord;
		c *= global_textureLod(tex_id, tc, 0);
	}
	if(spec_tone_mapping_hdr != 0) {
		c.rgb *= hdr_color_scale;
		// Same gamut-aware saturation adjustment as the 3D scene (see
		// tone_mapping_apply.comp): >100% expands toward the Rec.2020
		// gamut; the HDR10 PQ path below maps it back into Rec.2020.
		c.rgb = apply_saturation_scale_gamut(c.rgb, tm_hdr_saturation_scale * 0.01);
	}
	if(spec_tone_mapping_hdr == 2) {
		// HDR10 swapchain: convert tone-mapped linear scRGB color (1.0 = 80
		// nits, Rec.709 primaries) to PQ-encoded Rec.2020. UI elements are
		// alpha-blended directly onto the swapchain, so this blending now
		// happens in PQ (display-referred) space, which is the intended
		// behavior for HUD/menu overlays on HDR10 displays.
		c.rgb = scrgb_to_hdr10_pq(c.rgb);
	}
	outColor = c;
}
