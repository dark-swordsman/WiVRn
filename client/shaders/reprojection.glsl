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
	// This is the first box. When there are more, w also holds their number times 8
	vec4 box_dx; // w: 0 off, 1 cut out, 2 marking, 3 cut out with outline, plus the faded part, less than 1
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

// Separate version of this shader for more than one box, so that a single one costs nothing extra
layout(constant_id = 2) const bool many_boxes = false;

layout(set = 0, binding = 0) uniform sampler2D rgb[alpha + 1];

struct box_t
{
	vec4 dx;
	vec4 dy;
	vec4 d0;
	vec4 eye;
};
layout(set = 0, binding = 1) uniform boxes
{
	box_t extra[7];
};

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
float box_edge(box_t box, vec3 p)
{
	vec3 d = abs(1.0 - abs(p)) * vec3(box.dy.w, box.d0.w, box.eye.w);
	// One distance is 0 because the point is on a face, the middle one is the distance to the nearest edge
	float dist = max(min(d.x, d.y), min(max(d.x, d.y), d.z));
	float aa = max(fwidth(dist), 1e-5);
	return 1.0 - smoothstep(0.004, 0.004 + 1.5 * aa, dist);
}

// x: how much of the pixel is inside the passthrough box, y: how much of it is on the outline
vec2 box_coverage(box_t box)
{
	// Intersect the ray with the [-1, 1] cube
	vec3 dir = box.dx.xyz * inPosition.x + box.dy.xyz * inPosition.y + box.d0.xyz;
	dir = mix(dir, vec3(1e-6), lessThan(abs(dir), vec3(1e-6)));
	vec3 inv = 1.0 / dir;
	vec3 t1 = (-1.0 - box.eye.xyz) * inv;
	vec3 t2 = (1.0 - box.eye.xyz) * inv;
	vec3 near = min(t1, t2);
	vec3 far = max(t1, t2);
	float t_near = max(max(near.x, near.y), near.z);
	float t_far = min(min(far.x, far.y), far.z);

	// Negative outside of the outline: use it to get a soft edge, a few pixels wide
	float inside = t_far - t_near;
	float edge = clamp(inside / max(fwidth(inside) * 4.0, 1e-6), 0.0, 1.0);
	float coverage = t_far > 0.0 ? edge : 0.0;

	// The edges on the far side are dimmer
	float front = box_edge(box, box.eye.xyz + dir * t_near) * (t_near > 0.0 ? 1.0 : 0.0);
	float back = box_edge(box, box.eye.xyz + dir * t_far) * 0.4;
	return vec2(coverage, coverage * max(front, back)) * (1.0 - fract(box.dx.w));
}

// Strip with the frame number near the bottom of the picture: blue on black, so it can be read on any background
vec4 scan_strip()
{
	float y = abs(inPosition.y - 0.65);
	// While looking for the room: bars above and below, from red to green and longer the better it lines up. The scanner leaves them out
	float match_ = box_d0.w - 1.0;
	if (match_ >= 0.0 && y > 0.05 && y < 0.09 && abs(inPosition.x) < 0.53)
	{
		float good = box_d0.x; // good enough to use
		float x = inPosition.x + 0.5;
		if (abs(x - good) < 0.004)
			return vec4(1.0);
		// Greenish at the mark, wherever it is: from there on it is good enough
		float hue = match_ < good ? 0.66 * match_ / good : 0.66 + 0.34 * (match_ - good) / (1.0 - good);
		vec3 colour = vec3(clamp(2.0 - 2.0 * hue, 0.0, 1.0), clamp(2.0 * hue, 0.0, 1.0) * 0.8, 0.0);
		return vec4(x >= 0.0 && x < max(match_, 0.03) ? colour : vec3(0.08), 1.0);
	}
	if (y > 0.05 || abs(inPosition.x) > 0.53)
		return vec4(0.0);
	int cell = int(floor((inPosition.x + 0.5) * 20.0));
	bool on = y < 0.035 && cell >= 0 && cell < 20 && ((int(box_dy.w) >> (19 - cell)) & 1) == 1;
	return vec4(0.0, 0.0, on ? 0.35 : 0.0, 1.0);
}

void main()
{
	float mode = floor(many_boxes ? mod(box_dx.w, 8.0) : box_dx.w);
	if (mode > 3.5)
	{
		outColor = scan_strip();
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

	if (mode > 0.5)
	{
		if (alpha == 0)
			outColor.a = 1.0;

		const vec4 highlight = vec4(0.05, 0.8, 0.3, 1.0);
		vec2 coverage = box_coverage(box_t(box_dx, box_dy, box_d0, box_eye));
		if (mode < 2.5)
			coverage.y = 0.0;
		if (many_boxes)
		{
			// See through the picture where any box is
			int count = int(box_dx.w) / 8;
			for (int i = 0; i < count; ++i)
			{
				vec2 c = box_coverage(extra[i]);
				coverage.x = 1.0 - (1.0 - coverage.x) * (1.0 - c.x);
				if (extra[i].dx.w >= 3.0)
					coverage.y = max(coverage.y, c.y);
			}
		}
		if (mode > 1.5 && mode < 2.5)
			outColor = highlight * 0.5 * coverage.x;
		else
			outColor *= 1.0 - coverage.x;

		if (many_boxes || mode > 2.5)
			outColor = mix(outColor, highlight, coverage.y);
	}
}

#endif
