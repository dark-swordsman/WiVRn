/*
 * WiVRn VR streaming
 * Copyright (C) 2026  dark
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

// Paint on the surfaces that a room scan has already measured, see scenes/scan_paint.h

layout(push_constant) uniform pc
{
	// Room to eye, w: offset
	vec4 row_x;
	vec4 row_y;
	vec4 row_z;
	// Scale and offset from tangents to picture coordinates, x then y
	vec4 proj;
};

#ifdef VERT_SHADER

layout(location = 0) in ivec4 cell;

layout(location = 0) out vec2 outNdc;
layout(location = 1) flat out vec4 outLight;
layout(location = 2) out vec2 outUv;
layout(location = 3) flat out int outPoint; // number of a check point, -1 for paint and dots

void main()
{
	bool point = cell.w >= 16;
	vec4 world = vec4(vec3(cell.xyz) * (point ? 0.001 : 0.01), 1.0);
	float size = cell.w < 4 ? 0.069 : cell.w == 4 ? 0.012 : 0.008;
	vec3 p = vec3(dot(row_x, world), dot(row_y, world), dot(row_z, world));
	float w = -p.z;

	// A square facing the eye. Paint is slightly larger than its 6 cm steps so that neighbours touch
	vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) - 0.5;
	outUv = corner * 2.0;
	outPoint = point ? (cell.w - 16) >> 2 : -1;
	if (point)
		size = max(0.06, 0.05 * w); // readable from anywhere in the room
	p.xy += corner * size;

	vec2 clip = p.xy * proj.xz + w * proj.yw;
	// Nearer is larger, 1 at 10 cm
	gl_Position = vec4(clip, 0.1, w);
	outNdc = clip / max(w, 0.001);

	// Brighter where it is better measured, with slight variation so that the paint has a texture
	uint h = uint(cell.x * 73856093) ^ uint(cell.y * 19349663) ^ uint(cell.z * 83492791);
	float light = 0.10 + 0.15 * float(clamp(cell.w, 0, 3)) + 0.06 * float((h >> 8) & 255u) / 255.0;
	if (point)
	{
		int style = (cell.w - 16) & 3;
		outLight = style == 0 ? vec4(0.1, 0.55, 1.0, 1.0) : style == 1 ? vec4(0.1, 1.0, 0.25, 1.0) : vec4(1.0, 0.45, 0.0, 1.0);
	}
	else if (cell.w < 4)
		outLight = vec4(0.0, 0.0, light, 0.0); // only blue and no alpha: invisible to the scanner, which reads red
	else if (cell.w == 4)
		outLight = vec4(0.0, 0.9, 0.9, 1.0);
	else
		outLight = vec4(0.7, 0.25, 0.0, 1.0);
}
#endif

#ifdef FRAG_SHADER

layout(location = 0) in vec2 inNdc;
layout(location = 1) flat in vec4 inLight;
layout(location = 2) in vec2 inUv;
layout(location = 3) flat in int inPoint;

layout(location = 0) out vec4 outColor;

// 3 x 5 pixels per digit, the top left one is the highest bit
const int digits[10] = int[](31599, 11415, 29671, 29647, 23497, 31183, 31215, 29257, 31727, 31695);

bool digit(int d, vec2 p)
{
	ivec2 i = ivec2(floor(p * vec2(3.0, 5.0)));
	return p.x >= 0.0 && p.x < 1.0 && p.y >= 0.0 && p.y < 1.0 && ((digits[d] >> (14 - i.y * 3 - i.x)) & 1) == 1;
}

// A small ring with a dot at the exact place, and the number to the right above it
bool point_shape()
{
	float r = length(inUv);
	if (r < 0.05 || (r > 0.22 && r < 0.32))
		return true;
	vec2 p = (vec2(inUv.x, -inUv.y) - vec2(0.3, -1.0)) / vec2(0.3, 0.6);
	if (inPoint < 10)
		return digit(inPoint, p);
	return digit(inPoint / 10 % 10, p) || digit(inPoint % 10, p - vec2(1.25, 0.0));
}

void main()
{
	if (inPoint >= 0 && !point_shape())
		discard;
	// Keep the strip with the frame number readable
	if (inLight.a == 0.0 && abs(inNdc.y - 0.65) < 0.05 && abs(inNdc.x) < 0.53)
		discard;
	outColor = inLight;
}
#endif
