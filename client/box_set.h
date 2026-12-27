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

// The named passthrough boxes, in layouts that can be switched, and how they follow the real room.
// Plain data and maths, tested by tools/box_set_test.cpp. Reading and writing the settings file: box_set.cpp

#include "passthrough_box.h"

#include <algorithm>
#include <cmath>
#include <iosfwd>
#include <optional>
#include <string>
#include <vector>

namespace simdjson::dom
{
class element;
}

// A place in the room or of the room: turned around the vertical axis, then shifted
struct level_pose
{
	float yaw = 0;
	glm::vec3 shift{0};

	glm::vec3 operator()(glm::vec3 p) const
	{
		return glm::mat3_cast(glm::angleAxis(yaw, glm::vec3{0, 1, 0})) * p + shift;
	}
	level_pose operator*(const level_pose & b) const
	{
		return {std::remainder(yaw + b.yaw, float(2 * M_PI)), (*this)(b.shift)};
	}
	level_pose inverse() const
	{
		level_pose res{.yaw = -yaw};
		res.shift = -res(shift);
		return res;
	}
	void move(passthrough_box & b) const
	{
		b.origin = (*this)(b.origin);
		b.yaw = std::remainder(b.yaw + yaw, float(2 * M_PI));
	}
};

// From how far away something shows: like everything else, from a distance of its own, or always
struct shown_from
{
	enum class kind
	{
		standard,
		own,
		always,
	};
	static constexpr float min = 0.1, max = 3;
	kind how = kind::standard;
	float own = 0.7; // metres, kept while another kind is chosen

	float distance(float standard) const
	{
		return how == kind::always ? INFINITY : how == kind::own ? own : standard;
	}
	void save(std::ostream & json) const;
	void load(const simdjson::dom::element & e);
};

struct named_box
{
	std::string name;
	bool enabled = true;
	bool one_sided = false; // only visible from the front, where the marked front edge is
	bool piano = false; // the box that is saved with the room on the PC
	bool anchored = false; // its position belongs to box_set::place
	passthrough_box box;
	shown_from from;

	// Not saved
	bool near = false; // close enough to show
	float light = 0; // 0 to 1, how much of the room it shows
	bool fresh = false; // marked since the app started, without a jump of the coordinates after it
	bool behind = false; // the user is behind a one-sided box, see visible_from()

	// One-sided boxes disappear when the head goes behind their back face
	bool visible_from(glm::vec3 head)
	{
		if (not one_sided)
			return true;
		const auto v = box.get_volume();
		const float in_front = (v.to_box * (head - v.center)).z + v.half.z;
		// 2 cm each way, so that it doesn't flicker at the limit
		behind = in_front < (behind ? 0.02f : -0.02f);
		return not behind;
	}
};

struct box_layout
{
	std::string name;
	std::vector<named_box> boxes;
};

class box_set
{
public:
	static constexpr size_t max_boxes = 32;
	// Every box in view costs one ray test for every pixel: only the nearest ones are drawn, so that the worst case stays bounded
	static constexpr size_t max_drawn = 1 + passthrough_box::max_extra;
	static constexpr size_t max_layouts = 8;

	std::vector<box_layout> layouts;
	size_t active = 0;

	// Where the saved room was in our coordinates when it was last found
	std::string room;
	level_pose place;
	bool place_valid = false; // not saved: found since the app started, without a jump of the coordinates after it

	// Not saved: the box that the settings page shows
	size_t selected = 0;

	// Never empty
	box_layout & layout()
	{
		if (layouts.empty())
			layouts.push_back({.name = "Layout 1"});
		active = std::min(active, layouts.size() - 1);
		return layouts[active];
	}
	std::vector<named_box> & boxes()
	{
		return layout().boxes;
	}
	named_box * current()
	{
		auto & b = boxes();
		if (b.empty())
			return nullptr;
		selected = std::min(selected, b.size() - 1);
		return &b[selected];
	}
	const named_box * piano() const
	{
		const named_box * res = nullptr;
		for (size_t i = 0; i < layouts.size(); ++i)
			for (const auto & b: layouts[i].boxes)
				if (b.piano and b.box.valid() and (not res or i == active))
					res = &b;
		return res;
	}
	bool any_visible() const
	{
		return active < layouts.size() and std::ranges::any_of(layouts[active].boxes, [](const auto & b) { return b.enabled and b.box.valid(); });
	}

	// "Desk", then "Desk 2"
	std::string free_name(const std::string & wanted, const named_box * except = nullptr)
	{
		for (int n = 1;; ++n)
		{
			const std::string name = n == 1 ? wanted : wanted + " " + std::to_string(n);
			if (std::ranges::none_of(boxes(), [&](const auto & b) { return &b != except and b.name == name; }))
				return name;
		}
	}

	// Position marked or moved by hand
	void set_box(named_box & b, const passthrough_box & box)
	{
		b.box = box;
		b.fresh = true;
		b.anchored = place_valid;
	}
	named_box * add(const std::string & name, const passthrough_box & box)
	{
		if (boxes().size() >= max_boxes)
			return nullptr;
		named_box b{.name = free_name(name), .piano = not piano()};
		set_box(b, box);
		boxes().push_back(b);
		selected = boxes().size() - 1;
		return &boxes().back();
	}
	void remove_current()
	{
		auto & b = boxes();
		if (selected < b.size())
			b.erase(b.begin() + selected);
		selected = 0;
		if (b.empty() or piano())
			return;
		b.front().piano = true;
	}
	// A new layout starts as a copy of the current one
	bool add_layout()
	{
		if (layouts.size() >= max_layouts)
			return false;
		box_layout copy = layout();
		for (int n = 1;; ++n)
		{
			copy.name = "Layout " + std::to_string(n);
			if (std::ranges::none_of(layouts, [&](const auto & l) { return l.name == copy.name; }))
				break;
		}
		layouts.push_back(copy);
		active = layouts.size() - 1;
		return true;
	}
	void remove_layout()
	{
		if (layouts.size() < 2)
			return;
		layout();
		layouts.erase(layouts.begin() + active);
		active = active ? active - 1 : 0;
		selected = 0;
		if (not piano() and not boxes().empty())
			boxes().front().piano = true;
	}

	// The headset moved its coordinates: nothing is where we think it is
	void coordinates_changed()
	{
		place_valid = false;
		each([](named_box & b) { b.fresh = false; });
	}

	// The PC found the room. now: where it is in our coordinates (empty with an older recorder), saved_piano: where the piano box
	// was saved. Returns the names of boxes whose place is only a guess.
	//  - A box that belonged to the room moves along with it.
	//  - A box marked just now is already right.
	//  - The piano box is in the saved room, so it is always known.
	std::vector<std::string> found(const std::string & now_room, const std::optional<level_pose> & now, const passthrough_box & saved_piano)
	{
		std::vector<std::string> unsure;
		const bool same_room = now and not room.empty() and room == now_room;
		const level_pose move = same_room ? *now * place.inverse() : level_pose{};
		if (not piano())
			add("Piano", saved_piano);
		each([&](named_box & b) {
			if (b.anchored and same_room)
				move.move(b.box);
			else if (b.fresh and now)
				;
			else if (b.piano)
			{
				// Only the place and the size of the keyboard are saved on the PC
				b.box.origin = saved_piano.origin;
				b.box.yaw = saved_piano.yaw;
				b.box.width = saved_piano.width;
				b.box.depth = saved_piano.depth;
			}
			else
			{
				if (std::ranges::find(unsure, b.name) == unsure.end())
					unsure.push_back(b.name);
				if (not now)
					return;
			}
			b.anchored = now.has_value();
		});
		if (now)
		{
			room = now_room;
			place = *now;
			place_valid = true;
		}
		return unsure;
	}

	// The last recording became the saved room, in the coordinates of today
	void room_saved(const std::string & name)
	{
		each([&](named_box & b) { b.anchored = b.fresh or b.piano or (b.anchored and place_valid); });
		room = name;
		place = {};
		place_valid = true;
	}

	// The room was moved by hand, with everything in it
	void moved_by_hand(const level_pose & by)
	{
		each([&](named_box & b) { by.move(b.box); });
		place = by * place;
	}

	// The boxes of this layout for the PC, in the coordinates of the saved room. Empty while its place is not known.
	// Boxes with an uncertain place are left out
	std::string shared() const;

	// A named rectangle from the PC, in the coordinates of the saved room: "<number> <x> <y> <z> <yaw> <width> <depth> <above> <name>"
	static std::optional<named_box> parse_shared(const std::string & text, int64_t wanted);
	// False if there is one with that name already, or no space: boxes on the headset are never replaced
	bool add_shared(named_box b);

	void save(std::ostream & json) const;
	void load(const simdjson::dom::element & root);
	// Settings of piano11 and before: one box without a name
	void load_single(const passthrough_box & box);

private:
	template <typename F>
	void each(F && f)
	{
		for (auto & l: layouts)
			for (auto & b: l.boxes)
				f(b);
	}
};
