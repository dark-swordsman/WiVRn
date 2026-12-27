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

// Warnings about the real room, over the game. See client/room_guard.h and scenes/guard_view.h

layout(push_constant) uniform pc
{
	// Room to eye, w: offset
	vec4 row_x;
	vec4 row_y;
	vec4 row_z;
	// Scale and offset from tangents to picture coordinates, x then y
	vec4 proj;
	// Head and hands in the room, w: 1 if known
	vec4 who[3];
	// x: horizontal distance where it starts to show, 0: always. y: distance of full strength. z: strength.
	// w: things higher than this above a hand or the eyes don't count for it
	vec4 fade;
};

#ifdef VERT_SHADER

layout(location = 0) in vec4 a; // w: width
layout(location = 1) in vec3 b; // the same as a: a dot
layout(location = 2) in vec4 colour;

layout(location = 0) out vec2 outUv;
layout(location = 1) out vec4 outColour;
layout(location = 2) flat out int outDot;

float light(vec3 p)
{
	if (fade.x <= 0.0)
		return fade.z;
	// On the floor below: see storey in client/room_guard.h
	if (who[0].w > 0.0 && p.y < who[0].y - 2.1)
		return 0.0;
	float d = 1e6;
	for (int i = 0; i < 3; ++i)
		if (who[i].w > 0.0 && p.y <= who[i].y + fade.w)
			d = min(d, distance(p.xz, who[i].xz));
	return fade.z * clamp((fade.x - d) / max(fade.x - fade.y, 0.01), 0.0, 1.0);
}

vec3 to_eye(vec3 p)
{
	vec4 q = vec4(p, 1.0);
	return vec3(dot(row_x, q), dot(row_y, q), dot(row_z, q));
}

void main()
{
	vec2 corner = vec2(gl_VertexIndex & 1, gl_VertexIndex >> 1);
	outUv = corner * 2.0 - 1.0;
	outDot = a.xyz == b ? 1 : 0;
	float strength = light(corner.x < 0.5 ? a.xyz : b);
	outColour = vec4(colour.rgb, colour.a * strength);

	vec3 p = to_eye(a.xyz), q = to_eye(b);
	const float near = 0.05;
	gl_Position = vec4(0.0, 0.0, 2.0, 1.0); // nowhere
	if (strength <= 0.004 || (p.z > -near && q.z > -near))
		return;

	vec3 v;
	if (outDot == 1)
		v = p + vec3(outUv * max(a.w * 0.5, -p.z * 0.0015), 0.0);
	else
	{
		// Cut off what is behind the eye
		if (p.z > -near)
			p = mix(q, p, (q.z + near) / (q.z - p.z));
		else if (q.z > -near)
			q = mix(p, q, (p.z + near) / (p.z - q.z));
		v = corner.x < 0.5 ? p : q;
		vec3 side = cross(q - p, v);
		// At least about two pixels wide, or it would shimmer
		v += side / max(length(side), 1e-6) * outUv.y * max(a.w * 0.5, -v.z * 0.0015);
	}
	gl_Position = vec4(v.xy * proj.xz - v.z * proj.yw, 0.0, -v.z);
}
#endif

#ifdef FRAG_SHADER

layout(location = 0) in vec2 inUv;
layout(location = 1) in vec4 inColour;
layout(location = 2) flat in int inDot;

layout(location = 0) out vec4 outColor;

void main()
{
	float a;
	if (inDot == 1)
	{
		// A circle with a lighter inside
		float r = length(inUv);
		a = (1.0 - smoothstep(0.8, 1.0, r)) * (0.35 + 0.65 * smoothstep(0.35, 0.65, r));
	}
	else
		a = 1.0 - smoothstep(0.5, 1.0, abs(inUv.y));
	a *= inColour.a;
	outColor = vec4(inColour.rgb * a, a);
}
#endif
