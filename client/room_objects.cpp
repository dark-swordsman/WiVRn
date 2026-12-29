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

#include "room_objects.h"

#include <glm/gtc/quaternion.hpp>

namespace room_objects
{
static type kind(room_guard::boundary::shape s)
{
	using shape = room_guard::boundary::shape;
	return s == shape::wall ? type::wall : s == shape::edge ? type::edge
	                               : s == shape::zone       ? type::zone
	                                                        : type::box;
}
static room_guard::boundary::shape shape_of(type t)
{
	using shape = room_guard::boundary::shape;
	return t == type::wall ? shape::wall : t == type::edge ? shape::edge
	                               : t == type::zone       ? shape::zone
	                                                       : shape::box;
}

static object make(named_box & b, size_t i)
{
	return {{true, i}, type::cutout, &b.name, &b.enabled, &b.from, b.box.valid(), b.box};
}
static object make(room_guard::boundary & b, size_t i, const room_guard::set & guard, const box_set & boxes)
{
	object o{{false, i}, kind(b.kind), &b.name, &b.enabled, &b.from, guard.here(b, boxes), b.box};
	if (o.here)
		boxes.place.move(o.box);
	return o;
}

std::vector<object> all(room_guard::set & guard, box_set & boxes)
{
	std::vector<object> res;
	auto & cutouts = boxes.boxes();
	res.reserve(cutouts.size() + guard.boundaries.size());
	for (size_t i = 0; i < cutouts.size(); ++i)
		if (cutouts[i].box.valid()) // a new layout has one that was never marked
			res.push_back(make(cutouts[i], i));
	for (size_t i = 0; i < guard.boundaries.size(); ++i)
		res.push_back(make(guard.boundaries[i], i, guard, boxes));
	return res;
}

std::optional<object> find(room_guard::set & guard, box_set & boxes, ref r)
{
	if (r.cutout)
		return r.index < boxes.boxes().size() ? std::optional(make(boxes.boxes()[r.index], r.index)) : std::nullopt;
	return r.index < guard.boundaries.size() ? std::optional(make(guard.boundaries[r.index], r.index, guard, boxes)) : std::nullopt;
}

std::optional<object> chosen(room_guard::set & guard, box_set & boxes)
{
	// Whatever is left, if there is nothing of that kind any more
	const auto & cutouts = boxes.boxes();
	const auto marked = std::ranges::find_if(cutouts, [](const named_box & b) { return b.box.valid(); });
	if (marked == cutouts.end() and guard.boundaries.empty())
		return std::nullopt;
	if (guard.cutout_chosen ? marked == cutouts.end() : guard.boundaries.empty())
		guard.cutout_chosen = not guard.cutout_chosen;
	if (marked != cutouts.end() and (boxes.selected >= cutouts.size() or not cutouts[boxes.selected].box.valid()))
		boxes.selected = marked - cutouts.begin();
	guard.selected = std::min(guard.selected, std::max<size_t>(guard.boundaries.size(), 1) - 1);
	return find(guard, boxes, {guard.cutout_chosen, guard.cutout_chosen ? boxes.selected : guard.selected});
}

void choose(room_guard::set & guard, box_set & boxes, ref r)
{
	guard.cutout_chosen = r.cutout;
	(r.cutout ? boxes.selected : guard.selected) = r.index;
}

void put(room_guard::set & guard, box_set & boxes, ref r, const passthrough_box & box)
{
	if (r.cutout)
		boxes.set_box(boxes.boxes()[r.index], box);
	else
		guard.put(guard.boundaries[r.index], box, boxes);
}

void remove(room_guard::set & guard, box_set & boxes, ref r)
{
	(r.cutout ? boxes.selected : guard.selected) = r.index;
	if (r.cutout)
		boxes.remove_current();
	else
		guard.remove_current();
}

bool can_become(room_guard::set & guard, box_set & boxes, ref r, type to)
{
	const auto o = find(guard, boxes, r);
	if (not o or not o->here)
		return false;
	if (o->what == to)
		return true;
	if (o->what == type::zone or to == type::zone)
		return false;
	if (r.cutout) // the one that is saved with the room has to stay what it is
		return boxes.place_valid and not boxes.room.empty() and guard.boundaries.size() < room_guard::max_boundaries and not boxes.boxes()[r.index].piano;
	return to != type::cutout or boxes.boxes().size() < box_set::max_boxes;
}

bool become(room_guard::set & guard, box_set & boxes, ref r, type to)
{
	if (not can_become(guard, boxes, r, to))
		return false;
	auto o = *find(guard, boxes, r);
	if (o.what == to)
		return true;
	const std::string name = *o.name;
	const bool enabled = *o.enabled;
	const shown_from from = *o.from;
	if (to == type::cutout)
	{
		remove(guard, boxes, r);
		auto * b = boxes.add(name, o.box);
		b->enabled = enabled;
		b->from = from;
		b->piano = false; // that one was marked as such
	}
	else if (r.cutout)
	{
		// Boundaries have no space around them: it becomes part of their size
		auto & b = o.box;
		b.origin += glm::mat3_cast(glm::angleAxis(b.yaw, glm::vec3{0, 1, 0})) * glm::vec3{0, 0, b.front};
		b.depth += b.front;
		b.width += 2 * b.sides;
		b.front = b.sides = 0;
		auto * n = guard.add(name, shape_of(to), b, boxes);
		if (not n)
			return false;
		n->enabled = enabled;
		n->from = from;
		remove(guard, boxes, r);
	}
	else
	{
		guard.boundaries[r.index].kind = shape_of(to);
		choose(guard, boxes, r);
		return true;
	}
	choose(guard, boxes, {to == type::cutout, to == type::cutout ? boxes.boxes().size() - 1 : guard.boundaries.size() - 1});
	return true;
}
} // namespace room_objects
