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

// Warnings for walking around in the real room during a game: dots on real surfaces, boundaries placed by the user, and an
// outline of the floor plan. Everything is in the coordinates of the saved room and only shown while its place is known.
// A help, not a safety system: the boundary of the headset stays on.
// Plain data and maths, tested by tools/room_guard_test.cpp. Settings file: room_guard.cpp, drawing: scenes/guard_view.*

#include "box_set.h"

#include <array>
#include <cstdint>
#include <deque>
#include <iosfwd>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace room_guard
{
// Where the head and the hands are, in room coordinates. Empty: not tracked, so it can't warn about anything
struct body
{
	std::array<std::optional<glm::vec3>, 3> parts; // head, left hand, right hand
};

struct settings
{
	bool dots = false;
	bool boundaries = false;
	bool outline = false;
	bool suggestions = true; // show the ones from the scan on the settings page

	// Horizontal distances in metres: from here on it starts to show, and here it has its full strength
	float show = 0.7;
	float full = 0.3;
	// Things higher than this above a hand or the eyes are out of its reach, and don't count for it
	float above = 0.3;
	float dots_strength = 0.8;
	float boundaries_strength = 0.8;
	float outline_strength = 0.25;
	float outline_range = 3;

	// Only while the user moves, see class motion. Nothing warns somebody who sits and reaches out quickly
	bool moving_only = false;
	float moving_speed = 0.25; // metres per second. Looking around and shifting in a seat were measured at up to 0.12, walking is over 0.5
	float moving_hold = 25; // seconds after the last movement
};

struct boundary
{
	enum class shape
	{
		wall, // from the floor up
		box, // something with a depth
		edge, // a line, such as the edge of a table
		zone, // warns of nothing: while the user is in it, the PC shows the screens that belong to it
	};
	std::string name;
	std::string room; // the saved room it belongs to
	shape kind = shape::box;
	bool enabled = true;
	shown_from from;
	passthrough_box box; // in the coordinates of that room, without space in front and on the sides
	int64_t id = 0; // of a zone: the PC keeps its screens under this number, also when it gets another name

	// Not saved, see update()
	bool near = false;
	float light = 0; // 0 to 1
};

constexpr size_t max_boundaries = 500;
// The same limits as in room-scan/guard.py
constexpr size_t max_dots = 40'000;
constexpr size_t max_lines = 8'000;
constexpr size_t max_suggestions = 24;
constexpr uint16_t port = 47601;

// Horizontal distance from a point to a box, 0 inside. The height does not matter
float distance(const passthrough_box & b, glm::vec3 p);
// Things whose top is this far below the head are on another floor: nobody is that tall
constexpr float storey = 2.1;
// Nearest part of the body that could touch it. Low things count for all, things overhead only for a hand (or head) that is up there
float distance(const passthrough_box & b, const body & who, float above);

// The cutout boxes show from the same distance, unless they have their own. They are as good as there or not there: half of the
// real room is no use. who: in the coordinates of the headset, like the boxes. everything: show all, while they are edited
void update_boxes(std::vector<named_box> & boxes, const body & who, const settings & options, float seconds, bool everything = false);

struct set
{
	settings options;
	std::vector<boundary> boundaries;
	bool moving = true; // not saved: see motion
	float awake = 1; // not saved: fades everything while the user does not move, see update()
	size_t selected = 0;
	bool cutout_chosen = false; // not saved: the menu shows a passthrough box instead, box_set::selected

	bool any() const
	{
		return options.dots or options.boundaries or options.outline;
	}
	bool here(const boundary & b, const box_set & room) const
	{
		return room.place_valid and not room.room.empty() and b.room == room.room;
	}
	boundary * current()
	{
		return selected < boundaries.size() ? &boundaries[selected] : nullptr;
	}
	std::string free_name(const std::string & wanted, const boundary * except = nullptr) const;
	// The box is in the coordinates of the headset. Nothing if the room is not known, or there are too many
	boundary * add(const std::string & name, boundary::shape kind, const passthrough_box & box, const box_set & room);
	void remove_current();
	// The place of a boundary in the coordinates of the headset, and back
	void put(boundary & b, const passthrough_box & box, const box_set & room);

	// Fades the boundaries. seconds: since the last call. everything: show all, for the settings page
	void update(const body & who, const box_set & room, float seconds, bool everything = false);

	// The zones of the room for the PC, in its coordinates. Empty while its place is not known
	std::string shared_zones(const box_set & room) const;

	// The last recording becomes the saved room. Call before box_set::room_saved: `room` still has the old name and place.
	// Boundaries of the old room move along if its place is known, otherwise they stay with the old room
	void room_saved(const std::string & name, const box_set & room);

	void save(std::ostream & json) const;
	void load(const simdjson::dom::element & root);
};

// Is the room still where it was found? Coordinates that moved unnoticed would put every warning in the wrong place,
// and that is worse than no warning: when in doubt, no.
class trust
{
public:
	static constexpr float jump = 0.3f; // metres on top of what a head can move in the time
	static constexpr float speed = 4; // metres per second
	static constexpr double lost_time = 3; // seconds without tracking

	void found()
	{
		good = true;
		lost_since.reset();
	}
	void doubt()
	{
		good = false;
	}
	// head: empty while tracking is lost
	void update(double now, uint32_t stage_changes, std::optional<glm::vec3> head);
	bool operator()() const
	{
		return good;
	}

private:
	bool good = false;
	std::optional<uint32_t> changes;
	std::optional<std::pair<double, glm::vec3>> last;
	std::optional<double> lost_since;
	double last_call = 0;
};

// Does the user move about, or only look around? From the head alone, up and down as well
class motion
{
public:
	static constexpr double window = 0.5; // seconds: a head that turns is quick, but gets nowhere
	static constexpr float creep = 0.5; // metres from where it came to rest: slow steps count in the end

	// Show everything for a while, for example when the room was found
	void wake(double now)
	{
		until_from = now;
	}
	// head: empty while tracking is lost
	void update(double now, std::optional<glm::vec3> head, float speed);
	bool operator()(double now, float hold) const
	{
		return until_from and now - *until_from <= hold;
	}

private:
	std::deque<std::pair<double, glm::vec3>> path;
	std::optional<glm::vec3> rest;
	std::optional<double> until_from;
};

// The floor plan from the PC
struct plan
{
	std::string room;
	float floor = 0;
	std::vector<glm::vec3> dots;
	std::vector<std::array<glm::vec3, 2>> lines;
	std::vector<boundary> suggestions; // light and near are not used

	// One line of json, then dots and lines. Nothing if it is damaged or not finished
	static std::optional<plan> parse(std::span<const char> data);
	// Without the ones that are a boundary already
	void drop_known(const std::vector<boundary> & boundaries);
};

// One dot or line for the graphics card, in room coordinates. Must match shaders/room_guard.glsl
struct mark
{
	glm::vec3 a;
	float width;
	glm::vec3 b; // the same as a: a dot
	uint32_t colour; // red in the lowest byte, then green, blue and strength
};
static_assert(sizeof(mark) == 32);

constexpr uint32_t colour(float r, float g, float b, float a = 1)
{
	const auto c = [](float x) { return uint32_t((x < 0 ? 0 : x > 1 ? 1 : x) * 255 + 0.5f); };
	return c(r) | c(g) << 8 | c(b) << 16 | c(a) << 24;
}

// Height of the floor that the user stands on, for marking on stairs and other floors. head: above the recorded floor.
// Below 2 m it is that floor: people are of different sizes, and crouch
inline float standing_on(float head)
{
	return head > 2 ? head - 1.6f : 0;
}

// Edges of a boundary and a grid on its upright sides. pieces: in short pieces, so that only the part near the user can light up
void draw(std::vector<mark> & out, const passthrough_box & b, uint32_t colour, bool pieces = true);

// Dots sorted by place, so that only those around the user are drawn
class dot_grid
{
	static constexpr float cell = 0.5;
	glm::ivec2 from{0}, size{0};
	std::vector<uint32_t> start; // first dot of each cell

public:
	static constexpr uint32_t max_drawn = 12'000;
	std::vector<glm::vec3> sorted;

	dot_grid() = default;
	explicit dot_grid(std::vector<glm::vec3> dots);
	// First dot and number of dots, for all cells that reach within `range` of the body
	std::vector<std::pair<uint32_t, uint32_t>> near(const body & who, float range) const;
};
} // namespace room_guard
