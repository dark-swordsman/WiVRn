/*
 * WiVRn VR streaming
 * Copyright (C) 2022  Guillaume Meunier <guillaume.meunier@centraliens.net>
 * Copyright (C) 2022  Patrick Nicolas <patricknicolas@laposte.net>
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#version 450

layout(push_constant) uniform pc
{
	ivec4 rgb_rect;
	ivec4 a_rect;
	vec4 scale;
	vec4 bias;

	// passthrough box, see passthrough_box.h
	vec4 box_dx; // w: 0 off, 1 cut out, 2 marking, 3 cut out with outline
	vec4 box_dy; // w of these three: half size of the box in metres
	vec4 box_d0;
	vec4 box_eye;
};

#ifdef VERT_SHADER

layout (location = 0) in vec2 vPosition;
layout (location = 1) in uvec2 vUV;

layout(location = 0) out vec4 outUV;
layout(location = 1) out vec2 outPosition;

void main()
{
	gl_Position = vec4(vPosition, 0.0, 1.0);
	outPosition = vPosition;
	vec2 uv = vUV;
	outUV.xy = (uv + rgb_rect.xy) / rgb_rect.zw;
	outUV.zw = (uv + a_rect.xy) / a_rect.zw;
}
#endif

#ifdef FRAG_SHADER

layout(constant_id = 0) const int alpha = 1;
layout(constant_id = 1) const bool do_srgb = false;

layout(set = 0, binding = 0) uniform sampler2D rgb[alpha + 1];

layout(location = 0) in vec4 inUV;
layout(location = 1) in vec2 inPosition;

layout(location = 0) out vec4 outColor;

float sRGB_to_linear(float x)
{
	if (x <= 0.04045)
		return x / 12.92;
	return pow((x + 0.055) / 1.055, 2.4);
}

vec4 sRGB_to_linear_rgba(vec4 x)
{
	return vec4(
	        sRGB_to_linear(x.r),
	        sRGB_to_linear(x.g),
	        sRGB_to_linear(x.b),
	        x.a);
}

// How close a point on the surface of the box is to one of its edges: 1 on the edge
float box_edge(vec3 p)
{
	vec3 d = abs(1.0 - abs(p)) * vec3(box_dy.w, box_d0.w, box_eye.w);
	// One distance is 0 because the point is on a face, the middle one is the distance to the nearest edge
	float dist = max(min(d.x, d.y), min(max(d.x, d.y), d.z));
	float aa = max(fwidth(dist), 1e-5);
	return 1.0 - smoothstep(0.004, 0.004 + 1.5 * aa, dist);
}

// x: how much of the pixel is inside the passthrough box, y: how much of it is on the outline
vec2 box_coverage()
{
	// Intersect the ray with the [-1, 1] cube
	vec3 dir = box_dx.xyz * inPosition.x + box_dy.xyz * inPosition.y + box_d0.xyz;
	dir = mix(dir, vec3(1e-6), lessThan(abs(dir), vec3(1e-6)));
	vec3 inv = 1.0 / dir;
	vec3 t1 = (-1.0 - box_eye.xyz) * inv;
	vec3 t2 = (1.0 - box_eye.xyz) * inv;
	vec3 near = min(t1, t2);
	vec3 far = max(t1, t2);
	float t_near = max(max(near.x, near.y), near.z);
	float t_far = min(min(far.x, far.y), far.z);

	// Negative outside of the outline: use it to get a soft edge, a few pixels wide
	float inside = t_far - t_near;
	float edge = clamp(inside / max(fwidth(inside) * 4.0, 1e-6), 0.0, 1.0);
	float coverage = t_far > 0.0 ? edge : 0.0;

	// The edges on the far side are dimmer
	float front = box_edge(box_eye.xyz + dir * t_near) * (t_near > 0.0 ? 1.0 : 0.0);
	float back = box_edge(box_eye.xyz + dir * t_far) * 0.4;
	return vec2(coverage, coverage * max(front, back));
}

// Scan progress and frame number, as light to add in blue: the scanner on the PC only reads red
float scan_light()
{
	// Strip with the frame number, near the bottom of the picture
	vec2 strip = vec2((inPosition.x + 0.5) * 20.0, abs(inPosition.y - 0.65));
	if (strip.y < 0.07 && abs(inPosition.x) < 0.55)
	{
		int cell = int(floor(strip.x));
		if (strip.y > 0.035 || cell < 0 || cell > 19)
			return 0.0;
		return ((int(box_dy.w) >> (19 - cell)) & 1) == 1 ? 0.15 : 0.0;
	}

	vec3 dir = normalize(box_dx.xyz * inPosition.x + box_dy.xyz * inPosition.y + box_d0.xyz);
	vec2 field = vec2((degrees(atan(dir.x, -dir.z)) + 180.0) / 15.0, (degrees(asin(clamp(dir.y, -1.0, 1.0))) + 60.0) / 20.0);
	if (field.y < 0.0 || field.y >= 5.0)
		return 0.0;
	int i = (int(floor(field.x)) % 24) * 5 + int(floor(field.y));
	float words[5] = float[5](box_d0.w, box_eye.x, box_eye.y, box_eye.z, box_eye.w);
	if (((int(words[i / 24]) >> (23 - i % 24)) & 1) == 1)
		return 0.0; // done: clear view
	vec2 edge = abs(field - round(field)) * vec2(15.0, 20.0);
	return min(edge.x, edge.y) < 0.5 ? 0.12 : 0.03;
}

void main()
{
	if (box_dx.w > 3.5)
	{
		// No alpha: this is added to the passthrough picture
		outColor = vec4(0.0, 0.0, scan_light(), 0.0);
		return;
	}

	if (alpha == 1)
	{
		// Avoid sampling between the eyes
		vec2 a = inUV.zw;
		float d = a.x - 0.5;
		if (abs(d) *a_rect.z < 1)
			a.x += (d > 0 ? 1 : -1)  / float(a_rect.z);
		outColor = vec4(texture(rgb[0], inUV.xy).rgb, texture(rgb[1], a).r);
	}
	else
		outColor = texture(rgb[0], inUV.xy).rgba;

	if (do_srgb)
	{
		outColor = sRGB_to_linear_rgba(outColor);
	}

	if (alpha == 0)
	{
		outColor = outColor * scale + bias;
	}
	else if (outColor.a < 0.02)
	{
		outColor = vec4(0);
	}
	else
	{
		outColor.rgb /= outColor.a;
		outColor = outColor * scale + bias;
		outColor.rgb *= outColor.a;
	}

	if (box_dx.w > 0.5)
	{
		if (alpha == 0)
			outColor.a = 1.0;

		const vec4 highlight = vec4(0.05, 0.8, 0.3, 1.0);
		vec2 coverage = box_coverage();
		if (box_dx.w > 1.5 && box_dx.w < 2.5)
			outColor = highlight * 0.5 * coverage.x;
		else
			outColor *= 1.0 - coverage.x;

		if (box_dx.w > 2.5)
			outColor = mix(outColor, highlight, coverage.y);
	}
}

#endif
