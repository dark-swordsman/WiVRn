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

void main()
{
	vec4 world = vec4(vec3(cell.xyz) * 0.01, 1.0);
	float size = cell.w < 4 ? 0.069 : cell.w == 4 ? 0.012 : 0.008;
	vec3 p = vec3(dot(row_x, world), dot(row_y, world), dot(row_z, world));
	float w = -p.z;

	// A square facing the eye. Paint is slightly larger than its 6 cm steps so that neighbours touch
	vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1) - 0.5;
	p.xy += corner * size;

	vec2 clip = p.xy * proj.xz + w * proj.yw;
	// Nearer is larger, 1 at 10 cm
	gl_Position = vec4(clip, 0.1, w);
	outNdc = clip / max(w, 0.001);

	// Brighter where it is better measured, with slight variation so that the paint has a texture
	uint h = uint(cell.x * 73856093) ^ uint(cell.y * 19349663) ^ uint(cell.z * 83492791);
	float light = 0.10 + 0.15 * float(clamp(cell.w, 0, 3)) + 0.06 * float((h >> 8) & 255u) / 255.0;
	if (cell.w < 4)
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

layout(location = 0) out vec4 outColor;

void main()
{
	// Keep the strip with the frame number readable
	if (inLight.a == 0.0 && abs(inNdc.y - 0.65) < 0.05 && abs(inNdc.x) < 0.53)
		discard;
	outColor = inLight;
}
#endif
