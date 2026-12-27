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

// Editing boxes, walls and edges by pointing at them: what the ray of a controller hits, and what dragging does.
// Plain maths, tested by tools/room_edit_test.cpp. Used by scenes/stream_edit.cpp. All in one set of coordinates, y is up

#include "passthrough_box.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <glm/gtc/quaternion.hpp>
#include <limits>
#include <optional>
#include <utility>
#include <vector>

namespace room_edit
{
struct ray
{
	glm::vec3 from{0};
	glm::vec3 dir{0, 0, -1}; // length 1

	glm::vec3 at(float distance) const
	{
		return from + dir * distance;
	}
};

// Left and right are seen from the front. For walls and edges they are the two ends
enum class handle
{
	none,
	body,
	left,
	right,
	front,
	back,
	top,
	bottom,
};

// What can be done with a thing
enum class shape
{
	cutout, // moves in all directions
	box, // changes its height only when it is clearly lifted
	wall, // the same, has two ends
	edge, // has two ends
};

constexpr bool has_ends(shape s)
{
	return s == shape::wall or s == shape::edge;
}

inline std::vector<handle> handles(shape s)
{
	switch (s)
	{
		case shape::wall:
			return {handle::left, handle::right, handle::top, handle::bottom};
		case shape::edge:
			return {handle::left, handle::right};
		default:
			return {handle::left, handle::right, handle::front, handle::back, handle::top, handle::bottom};
	}
}

inline glm::mat3 turn(float yaw)
{
	return glm::mat3_cast(glm::angleAxis(yaw, glm::vec3{0, 1, 0}));
}

// Left and right end of the marked line of a wall or edge
inline std::pair<glm::vec3, glm::vec3> ends(const passthrough_box & b)
{
	const glm::vec3 half = turn(b.yaw) * glm::vec3{b.width / 2, 0, 0};
	return {b.origin - half, b.origin + half};
}

// A place in the room that was touched: where it is on the map, and where it really is
struct touch
{
	glm::vec3 map, real;
};

// What of a thing can be touched: both ends of a wall or an edge, all four corners of a box or cutout
inline std::vector<glm::vec3> corners(const passthrough_box & b, shape s)
{
	const auto [left, right] = ends(b);
	if (has_ends(s))
		return {left, right};
	const glm::vec3 back = turn(b.yaw) * glm::vec3{0, 0, -b.depth};
	return {left, right, left + back, right + back};
}

// Turn (around the vertical axis) and shift that bring the map onto what was touched. Heights stay as they are: old.y.
// With one place, or all of them close together, only the shift is found and the old turn is kept
inline std::pair<float, glm::vec3> fit(const std::vector<touch> & places, float old_yaw, glm::vec3 old_shift)
{
	constexpr float apart = 0.5; // metres: a shorter distance would turn everything by the error of the hand
	if (places.empty())
		return {old_yaw, old_shift};
	glm::vec3 m{0}, r{0};
	for (const auto & p: places)
	{
		m += p.map / float(places.size());
		r += p.real / float(places.size());
	}
	float far = 0, along = 0, across = 0;
	for (const auto & p: places)
	{
		const glm::vec3 a = p.map - m, b = p.real - r;
		far = std::max(far, std::hypot(a.x, a.z));
		along += a.x * b.x + a.z * b.z;
		across += a.z * b.x - a.x * b.z;
	}
	const float yaw = far * 2 < apart ? old_yaw : std::atan2(across, along);
	glm::vec3 shift = r - turn(yaw) * m;
	shift.y = old_shift.y;
	return {yaw, shift};
}

// The same wall between two other ends. Unchanged if they are too close together
inline passthrough_box between(passthrough_box b, glm::vec3 left, glm::vec3 right)
{
	glm::vec3 x = right - left;
	x.y = 0;
	const float width = glm::length(x);
	if (width < passthrough_box::min_width)
		return b;
	b.width = width;
	b.yaw = std::atan2(-x.z, x.x);
	b.origin = {(left.x + right.x) / 2, b.origin.y, (left.z + right.z) / 2};
	return b;
}

inline glm::vec3 handle_position(const passthrough_box & b, shape s, handle h)
{
	const auto v = b.get_volume();
	const glm::mat3 r = glm::transpose(v.to_box);
	switch (h)
	{
		case handle::left:
		case handle::right:
			if (has_ends(s))
			{
				auto [l, r] = ends(b);
				glm::vec3 p = h == handle::left ? l : r;
				p.y = v.center.y;
				return p;
			}
			return v.center + r * glm::vec3{h == handle::left ? -v.half.x : v.half.x, 0, 0};
		case handle::front:
			return v.center + r * glm::vec3{0, 0, v.half.z};
		case handle::back:
			return v.center - r * glm::vec3{0, 0, v.half.z};
		case handle::top:
			return v.center + glm::vec3{0, v.half.y, 0};
		case handle::bottom:
			return v.center - glm::vec3{0, v.half.y, 0};
		default:
			return v.center;
	}
}

// Distance along the ray to the box, and if the ray starts inside: then it is the distance to the way out.
// Thin things are easier to hit than they look
inline std::optional<std::pair<float, bool>> hit(const passthrough_box & b, const ray & r)
{
	const auto v = b.get_volume();
	const glm::vec3 half = glm::max(v.half, glm::vec3(0.03f));
	const glm::vec3 from = v.to_box * (r.from - v.center), dir = v.to_box * r.dir;
	float near = 0, far = std::numeric_limits<float>::max();
	for (int i = 0; i < 3; ++i)
	{
		if (std::abs(dir[i]) < 1e-6f)
		{
			if (std::abs(from[i]) > half[i])
				return std::nullopt;
			continue;
		}
		const float a = (-half[i] - from[i]) / dir[i], c = (half[i] - from[i]) / dir[i];
		near = std::max(near, std::min(a, c));
		far = std::min(far, std::max(a, c));
	}
	if (near > far)
		return std::nullopt;
	return near > 0 ? std::pair{near, false} : std::pair{far, true};
}

// How far off the ray a point may be to be meant: 4 cm nearby, more in the distance
inline std::optional<std::pair<float, float>> aims_at(const ray & r, glm::vec3 p)
{
	const float along = glm::dot(p - r.from, r.dir);
	if (along < 0.02f)
		return std::nullopt;
	const float off = glm::distance(p, r.at(along)) / std::max(0.04f, 0.035f * along);
	return off < 1 ? std::optional(std::pair{off, along}) : std::nullopt;
}

// The handle that the ray means best, and how far away it is
inline std::pair<handle, float> pick_handle(const passthrough_box & b, shape s, const ray & r)
{
	std::pair res{handle::none, 0.f};
	float best = 1;
	for (handle h: handles(s))
		if (const auto a = aims_at(r, handle_position(b, s, h)); a and a->first < best)
		{
			best = a->first;
			res = {h, a->second};
		}
	return res;
}

// The side of a wall or solid box whose edge the ray hits, without aiming at its dot: near the top, the bottom, or an end of a wall
inline std::pair<handle, float> pick_edge(const passthrough_box & b, shape s, const ray & r)
{
	if (s != shape::wall and s != shape::box)
		return {handle::none, 0};
	const auto h = hit(b, r);
	if (not h or h->second)
		return {handle::none, 0};
	const auto v = b.get_volume();
	const glm::vec3 p = v.to_box * (r.at(h->first) - v.center);
	// 5 cm, more in the distance, but most of the thing is there to move it
	const auto near = [&](float half) { return std::min(std::max(0.05f, 0.03f * h->first), half * 0.3f); };
	const float vertical = v.half.y - std::abs(p.y), sideways = v.half.x - std::abs(p.x);
	const bool y = vertical < near(v.half.y), x = s == shape::wall and sideways < near(v.half.x);
	if (y and (not x or vertical < sideways))
		return {p.y > 0 ? handle::top : handle::bottom, h->first};
	if (x)
		return {p.x > 0 ? handle::right : handle::left, h->first};
	return {handle::none, 0};
}

// Point of the line through p along d that is nearest to the ray. Nothing if they are almost parallel
inline std::optional<float> along_line(glm::vec3 p, glm::vec3 d, const ray & r)
{
	const float c = glm::dot(d, r.dir), n = 1 - c * c;
	if (n < 0.01f)
		return std::nullopt;
	const glm::vec3 w = p - r.from;
	return (c * glm::dot(r.dir, w) - glm::dot(d, w)) / n;
}

constexpr float lift = 0.12; // metres up or down before a wall or solid box leaves its height

// From grabbing something to letting it go. Always counted from the start, so nothing adds up
struct drag
{
	handle what = handle::none;
	passthrough_box start;
	float reach = 1; // distance along the ray where it is held, changed with the stick
	glm::vec3 held{0}; // that point at the start
	float line = 0; // for the sides: where on their line the ray was
	float turned = 0;

	static drag begin(const passthrough_box & b, shape s, handle h, float reach, const ray & r)
	{
		drag d{.what = h, .start = b, .reach = reach, .held = r.at(reach)};
		if (const auto [p, dir] = d.side(s); dir != glm::vec3(0))
			d.line = along_line(p, dir, r).value_or(0);
		return d;
	}

	// The line on which a side is moved: through its handle, outwards. No direction: it moves freely
	std::pair<glm::vec3, glm::vec3> side(shape s) const
	{
		const glm::mat3 m = turn(start.yaw);
		glm::vec3 d{0};
		switch (what)
		{
			case handle::left:
			case handle::right:
				if (not has_ends(s))
					d = m * glm::vec3{what == handle::left ? -1 : 1, 0, 0};
				break;
			case handle::front:
				d = m * glm::vec3{0, 0, 1};
				break;
			case handle::back:
				d = m * glm::vec3{0, 0, -1};
				break;
			case handle::top:
				d = {0, 1, 0};
				break;
			case handle::bottom:
				d = {0, -1, 0};
				break;
			default:
				break;
		}
		return {handle_position(start, s, what), d};
	}

	// last: the result before, kept if the ray says nothing
	passthrough_box move(shape s, const ray & r, const passthrough_box & last) const
	{
		passthrough_box b = start;
		const auto [p, dir] = side(s);
		if (dir != glm::vec3(0))
		{
			const auto t = along_line(p, dir, r);
			if (not t)
				return last;
			float by = std::clamp(*t - line, -20.f, 20.f);
			switch (what)
			{
				case handle::left:
				case handle::right:
					by = std::max(by, passthrough_box::min_width - start.width);
					b.width += by;
					b.origin += dir * (by / 2);
					break;
				case handle::front:
					by = std::max(by, passthrough_box::min_depth - start.depth);
					b.depth += by;
					b.origin += dir * by;
					break;
				case handle::back:
					b.depth = std::max(b.depth + by, passthrough_box::min_depth);
					break;
				case handle::top:
					b.above = std::max(b.above + by, 0.02f - b.below);
					break;
				default:
					b.below = std::max(b.below + by, 0.02f - b.above);
					break;
			}
			return b;
		}
		glm::vec3 by = r.at(reach) - held;
		if (s == shape::wall or s == shape::box)
			// It stands on something: lift it clearly to change that. Then it follows without a jump
			by.y = what != handle::body ? 0 : by.y > lift ? by.y - lift : by.y < -lift ? by.y + lift : 0;
		if (what == handle::body)
		{
			// Turns around the place where it is held
			b.origin = held + turn(turned) * (b.origin - held) + by;
			b.yaw = std::remainder(b.yaw + turned, float(2 * M_PI));
			return b;
		}
		auto [left, right] = ends(start);
		(what == handle::left ? left : right) += by;
		b.origin.y += by.y;
		return between(b, left, right);
	}
};

// Heights of the bottom and the top
inline std::pair<float, float> heights(const passthrough_box & b)
{
	return {b.origin.y - b.below, b.origin.y + b.above};
}
// Moves the bottom or the top somewhere else. The other one stays, at least 2 cm away
inline void set_bottom(passthrough_box & b, float y)
{
	b.below = std::max(b.origin.y - y, 0.02f - b.above);
}
inline void set_top(passthrough_box & b, float y)
{
	b.above = std::max(y - b.origin.y, 0.02f - b.below);
}

// Horizontal distance
inline float apart(glm::vec3 a, glm::vec3 b)
{
	return std::hypot(a.x - b.x, a.z - b.z);
}
constexpr float joined = 0.03; // corners this close belong together
constexpr float snap = 0.08; // and from here on they are pulled together
} // namespace room_edit
