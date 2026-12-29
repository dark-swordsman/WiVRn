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

// Everything the user marked, as one list: cutouts that show the real room, and walls, boxes and edges that warn of it.
// They are stored in two places (box_set.h: layouts, in the coordinates of the headset; room_guard.h: in those of the room).
// This makes them look alike for the menus. Tested by tools/room_objects_test.cpp

#include "box_set.h"
#include "room_guard.h"

#include <optional>
#include <vector>

namespace room_objects
{
enum class type
{
	wall,
	box,
	edge,
	cutout,
	zone, // screens of the PC
};

struct ref
{
	bool cutout = false;
	size_t index = 0;
	bool operator==(const ref &) const = default;
};

struct object
{
	ref where;
	type what{};
	std::string * name = nullptr;
	bool * enabled = nullptr;
	shown_from * from = nullptr;
	bool here = true; // its place is known
	passthrough_box box; // in the coordinates of the headset, only if it is here
};

// All of them, or nothing if there is no such thing
std::vector<object> all(room_guard::set & guard, box_set & boxes);
std::optional<object> find(room_guard::set & guard, box_set & boxes, ref r);

// The one that the menu shows
std::optional<object> chosen(room_guard::set & guard, box_set & boxes);
void choose(room_guard::set & guard, box_set & boxes, ref r);

// Position or size changed, in the coordinates of the headset
void put(room_guard::set & guard, box_set & boxes, ref r, const passthrough_box & box);

void remove(room_guard::set & guard, box_set & boxes, ref r);

// Turns one into another kind. Its place, size, name and distance stay. Not possible: nothing changes
bool can_become(room_guard::set & guard, box_set & boxes, ref r, type to);
bool become(room_guard::set & guard, box_set & boxes, ref r, type to);
} // namespace room_objects
