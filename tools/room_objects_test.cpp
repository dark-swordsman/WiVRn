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

// One list for cutouts, walls, boxes and edges

#include "room_objects.h"
#include <cstdio>
#include <cstdlib>

using namespace room_objects;
#define CHECK(x) ((x) ? void() : (std::printf("line %d: %s\n", __LINE__, #x), std::exit(1)))
static bool near(float a, float b) { return std::abs(a - b) < 1e-3; }
static bool same(const passthrough_box & a, const passthrough_box & b)
{
	const auto v = a.get_volume(), w = b.get_volume();
	return glm::distance(v.center, w.center) < 1e-3 and glm::distance(v.half, w.half) < 1e-3 and near(std::remainder(a.yaw - b.yaw, 2 * M_PI), 0);
}

int main()
{
	room_guard::set guard;
	box_set boxes;
	boxes.room = "room";
	boxes.place = {0.7, {1, 0.2, -2}};
	boxes.place_valid = true;
	CHECK(all(guard, boxes).empty() and not chosen(guard, boxes) and not find(guard, boxes, {true, 0}));
	const passthrough_box place{.origin = {0.3, 0.9, -1}, .yaw = 0.4, .width = 1.2, .depth = 0.5, .above = 0.3, .below = 0.6, .front = 0.1, .sides = 0.05};
	auto flat = place;
	flat.front = flat.sides = 0;
	CHECK(boxes.add("Piano", place) and boxes.add("Desk", place) and guard.add("Wall", room_guard::boundary::shape::wall, flat, boxes) and guard.add("Shelf", room_guard::boundary::shape::box, flat, boxes));
	auto list = all(guard, boxes);
	CHECK(list.size() == 4 and list[0].what == type::cutout and list[2].what == type::wall and list[3].what == type::box);
	CHECK(same(list[0].box, place) and same(list[2].box, flat) and list[3].here);

	choose(guard, boxes, {true, 1});
	CHECK(*chosen(guard, boxes)->name == "Desk");
	choose(guard, boxes, {false, 0});
	CHECK(*chosen(guard, boxes)->name == "Wall");

	// Between the kinds of boundaries: only the kind changes
	CHECK(become(guard, boxes, {false, 0}, type::edge) and guard.boundaries[0].kind == room_guard::boundary::shape::edge and same(find(guard, boxes, {false, 0})->box, flat));
	// A cutout becomes a solid box of the same size, with everything else
	boxes.boxes()[1].from = {shown_from::kind::own, 1.5};
	boxes.boxes()[1].enabled = false;
	CHECK(become(guard, boxes, {true, 1}, type::box));
	auto o = *chosen(guard, boxes);
	CHECK(o.what == type::box and *o.name == "Desk" and not *o.enabled and near(o.from->own, 1.5) and o.from->how == shown_from::kind::own and same(o.box, place));
	CHECK(boxes.boxes().size() == 1 and guard.boundaries.size() == 3);
	// and back
	CHECK(become(guard, boxes, o.where, type::cutout));
	o = *chosen(guard, boxes);
	CHECK(o.what == type::cutout and *o.name == "Desk" and not *o.enabled and same(o.box, place) and not boxes.boxes()[1].piano and guard.boundaries.size() == 2);
	// The one of the room can't, and nothing can while its place is not known
	CHECK(boxes.boxes()[0].piano and not become(guard, boxes, {true, 0}, type::wall) and boxes.boxes().size() == 2);
	while (boxes.add("X", place))
		;
	CHECK(not become(guard, boxes, {false, 0}, type::cutout) and guard.boundaries.size() == 2);

	auto moved = flat;
	moved.origin.x += 1;
	put(guard, boxes, {false, 1}, moved);
	CHECK(same(find(guard, boxes, {false, 1})->box, moved));
	boxes.place_valid = false;
	CHECK(not find(guard, boxes, {false, 1})->here and not become(guard, boxes, {false, 1}, type::wall) and not become(guard, boxes, {true, 1}, type::wall));
	remove(guard, boxes, {false, 0});
	remove(guard, boxes, {false, 0});
	guard.cutout_chosen = false;
	CHECK(guard.boundaries.empty() and chosen(guard, boxes)->where.cutout);
	std::puts("ok");
}
