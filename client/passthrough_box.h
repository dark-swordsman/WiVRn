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

#pragma once

// A box fixed in the room, inside which the streamed image is cut out to show passthrough.
// Everything here is plain maths, tested by tools/passthrough_box_test.cpp

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>

struct passthrough_box
{
	// Middle of the marked front edge, at the height of the marked corners, in stage space
	glm::vec3 origin{0};
	// Rotation around the vertical axis. In box axes, +x is along the front edge and -z goes towards the back
	float yaw = 0;
	float width = 0;
	float depth = 0;
	// Extra room around the marked surface, in metres
	float above = default_above;
	float below = default_below;
	float front = default_front;
	float sides = default_sides;

	static constexpr float default_above = 0.25;
	static constexpr float default_below = 0.05;
	static constexpr float default_front = 0.10;
	static constexpr float default_sides = 0.03;

	static constexpr float min_width = 0.05;
	static constexpr float min_depth = 0.03;

	bool valid() const
	{
		return width >= min_width and depth >= min_depth;
	}

	// front_a and front_b are the two ends of the front edge in any order, back is any point on the back edge
	static passthrough_box from_points(glm::vec3 front_a, glm::vec3 front_b, glm::vec3 back, const passthrough_box & margins)
	{
		passthrough_box box = margins;
		box.origin = (front_a + front_b) * 0.5f;
		// tilted edges make a level box: use the average height
		glm::vec3 edge = front_b - front_a;
		edge.y = 0;
		box.width = glm::length(edge);
		box.depth = 0;
		if (box.width < 1e-4f)
			return box;

		glm::vec3 x = edge / box.width;
		glm::vec3 z{-x.z, 0, x.x}; // cross(x, up)
		float d = -glm::dot(back - box.origin, z);
		// With no depth yet the sign is only rounding noise: ignore it or the box flips every frame
		if (d < -1e-3f)
		{
			// the corners were given right to left
			x = -x;
			d = -d;
		}
		box.depth = std::max(d, 0.f);
		// rotation around y maps (1, 0, 0) to (cos, 0, -sin)
		box.yaw = std::atan2(-x.z, x.x);
		return box;
	}

	struct volume
	{
		glm::vec3 center;
		glm::vec3 half;
		glm::mat3 to_box; // rotation from stage axes to box axes
	};

	volume get_volume() const
	{
		const glm::mat3 to_world = glm::mat3_cast(glm::angleAxis(yaw, glm::vec3{0, 1, 0}));
		const glm::vec3 half{
		        std::max(width / 2 + sides, 0.005f),
		        std::max((above + below) / 2, 0.005f),
		        std::max((depth + front) / 2, 0.005f),
		};
		return {
		        .center = origin + to_world * glm::vec3{0, (above - below) / 2, (front - depth) / 2},
		        .half = half,
		        .to_box = glm::transpose(to_world),
		};
	}

	enum class mode
	{
		off = 0,
		cutout = 1, // passthrough inside the box, stream outside
		marking = 2, // passthrough everywhere, the box is a translucent highlight
		outline = 3, // cutout, with the edges of the box drawn on top
		scan = 4, // passthrough everywhere, with a frame number for the scanner
	};

	// Shader parameters, for one eye. The box is scaled to a [-1, 1] cube.
	// Ray direction for normalised device coordinates (x, y): dx * x + dy * y + d0
	struct uniform
	{
		glm::vec4 dx{0}; // w: mode, plus how much of the box is faded out (0 to 0.99)
		glm::vec4 dy{0}; // w of these three: half size of the box in metres
		glm::vec4 d0{0};
		glm::vec4 eye{0};
	};

	// All boxes for one eye. The first one is in the push constants, the others in a uniform buffer
	static constexpr size_t max_extra = 7;
	struct uniforms
	{
		uniform first;
		std::array<uniform, max_extra> extra{};
		uint32_t extra_count = 0;

		bool active() const
		{
			return first.dx.w > 0;
		}
		// Boxes that don't fit are left out
		void add(const uniform & u)
		{
			if (not active())
				first = u;
			else if (extra_count < max_extra)
				extra[extra_count++] = u;
		}
	};

	// A cut-out that is nowhere: keeps passthrough running while all boxes are out of view
	static uniform nothing()
	{
		return {.dx = {0, 0, 0, float(mode::cutout)}, .eye = {5, 5, 5, 1}};
	}

	// False if no pixel of the picture can show the box. May be true for a box just outside of it
	static bool in_view(const uniform & u)
	{
		// Corners of the box as x, y and distance in picture coordinates: the inverse of the ray direction
		const glm::mat3 to_ray(glm::vec3(u.dx), glm::vec3(u.dy), glm::vec3(u.d0));
		if (std::abs(glm::determinant(to_ray)) < 1e-12f)
			return true;
		const glm::mat3 to_picture = glm::inverse(to_ray);
		int out[5]{};
		for (int i = 0; i < 8; ++i)
		{
			const glm::vec3 corner{i & 1 ? 1 : -1, i & 2 ? 1 : -1, i & 4 ? 1 : -1};
			const glm::vec3 p = to_picture * (corner - glm::vec3(u.eye));
			out[0] += p.x < -p.z;
			out[1] += p.x > p.z;
			out[2] += p.y < -p.z;
			out[3] += p.y > p.z;
			out[4] += p.z < 0;
		}
		return std::ranges::none_of(out, [](int n) { return n == 8; });
	}

	// Frame number for the strip of 20 cells: fixed marks at the ends, 12 bits of number, 4 bits of checksum
	static uint32_t scan_code(uint32_t n)
	{
		n &= 4095;
		const uint32_t check = (n ^ n >> 4 ^ n >> 8 ^ 5) & 15;
		return 0b101u << 17 | n << 5 | check << 1 | 1;
	}

	// How well the room lines up, from 0 (30 cm off or worse) to 1 (best, in mm: where the search ends by itself)
	static constexpr int good_match = 50; // mm, good enough to use: the meter has a mark there
	static float match_shown(int mm, int best)
	{
		return mm <= 0 ? 0 : std::clamp(std::log(300.f / mm) / std::log(300.f / best), 0.f, 1.f);
	}

	// Shader parameters for mode::scan. match: see above, less than 0 for no meter
	static uniform scan_uniform(uint32_t frame, float match = -1, float mark = 0)
	{
		return {
		        .dx = {0, 0, 0, float(mode::scan)},
		        .dy = {0, 0, 0, float(scan_code(frame))}, // exact in a float
		        .d0 = {mark, 0, 0, match < 0 ? 0 : 1 + match},
		};
	}

	// The headset only corrects the streamed image for rotation when displaying it, so a pixel ends up
	// in the direction it had when rendered, seen from the current eye position.
	//
	// image_orientation: orientation of the streamed image
	// eye_position: position of the eye at display time
	// tan_*: field of view of the streamed image, angles have the OpenXR sign convention
	uniform get_uniform(mode m, glm::quat image_orientation, glm::vec3 eye_position, float tan_left, float tan_right, float tan_up, float tan_down, float strength = 1) const
	{
		if (m == mode::off)
			return {};

		const volume v = get_volume();
		const glm::mat3 rot = v.to_box * glm::mat3_cast(image_orientation);
		// y points down in vulkan
		const glm::vec3 dx = rot * glm::vec3{(tan_right - tan_left) / 2, 0, 0} / v.half;
		const glm::vec3 dy = rot * glm::vec3{0, (tan_down - tan_up) / 2, 0} / v.half;
		const glm::vec3 d0 = rot * glm::vec3{(tan_right + tan_left) / 2, (tan_up + tan_down) / 2, -1} / v.half;
		const glm::vec3 eye = v.to_box * (eye_position - v.center) / v.half;

		return {
		        .dx = {dx, float(m) + std::clamp(1 - strength, 0.f, 0.99f)},
		        .dy = {dy, v.half.x},
		        .d0 = {d0, v.half.y},
		        .eye = {eye, v.half.z},
		};
	}
};
