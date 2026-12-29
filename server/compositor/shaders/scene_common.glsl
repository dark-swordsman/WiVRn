// SPDX-License-Identifier: GPL-3.0-or-later
// Part of WiVRn Piano, an unofficial fork of WiVRn. Guide: docs/layer-depth.md

/*
 * How far away the game's picture is, worked out from the difference between the two eyes. All steps work on a small
 * copy of the picture. "Nearness" is 1/distance along the view axis: the shift between the eyes is proportional to it.
 */
layout(local_size_x = 8, local_size_y = 8, local_size_z = 1) in;

struct eye_data
{
	vec4 tangents;      // of the left and upper edge, then from there to the right and lower edge
	vec4 image;         // where the view is in the program's image: offset and size
	mat4 to_other;      // from this eye to the other one
	vec4 past_tangents; // the same for the last frame
	mat4 to_past;       // from this eye to where it was in the last frame
};
layout(set = 0, binding = 0, std140) uniform restrict Config
{
	eye_data eyes[2];
	float nearness_step; // so that one step is half a pixel
	int steps;
	int has_past;
} ubo;

layout(set = 0, binding = 1) uniform sampler2D colour;       // of the program, for this eye
layout(set = 0, binding = 2) uniform sampler2DArray small;   // small copy of both eyes
layout(set = 0, binding = 3) uniform sampler2DArray before;  // result of the step before: nearness, sureness
layout(set = 0, binding = 4) uniform sampler2DArray past;    // result of the last frame

layout(push_constant) uniform Step
{
	int eye;
	int stride;
} step_;

#define EYE ubo.eyes[step_.eye]
#define OTHER ubo.eyes[1 - step_.eye]

vec3 ray(vec2 uv) { return vec3(EYE.tangents.xy + uv * EYE.tangents.zw, -1.0); }

// Where a point seen from this eye is in another view, by its nearness. z: nearness from there
vec3 project(mat4 to, vec4 tangents, vec3 ray, float nearness)
{
	vec3 p = mat3(to) * ray + to[3].xyz * nearness;
	return p.z > -1e-3 ? vec3(-9.0) : vec3((p.xy / -p.z - tangents.xy) / tangents.zw, nearness / -p.z);
}
bool inside(vec2 uv) { return all(greaterThanEqual(uv, vec2(0.0))) && all(lessThanEqual(uv, vec2(1.0))); }
