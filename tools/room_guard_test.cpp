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

// Test of the room warnings (client/room_guard.*), run by tools/test-boxes.sh

#include "../client/room_guard.h"

#include <cmath>
#include <cstring>
#include <array>
#include <iostream>
#include <simdjson.h>
#include <sstream>

using namespace room_guard;

static int failures = 0;
#define CHECK(x) \
	do \
	{ \
		if (not(x)) \
		{ \
			++failures; \
			std::cout << "line " << __LINE__ << ": " << #x << "\n"; \
		} \
	} while (0)

static bool near(float a, float b, float tolerance = 1e-3) { return std::abs(a - b) < tolerance; }
static passthrough_box box_at(glm::vec3 at, float width, float depth, float above, float below = 0, float yaw = 0)
{
	return {.origin = at, .yaw = yaw, .width = width, .depth = depth, .above = above, .below = below, .front = 0, .sides = 0};
}
static box_set known(level_pose place = {})
{
	box_set r;
	r.room = "r";
	r.place = place;
	r.place_valid = true;
	return r;
}
static std::string head(int dots, int lines, const std::string & more = "")
{
	return "{\"version\":1,\"room\":\"r\",\"floor\":0.5,\"dots\":" + std::to_string(dots) + ",\"lines\":" + std::to_string(lines) + more + "}\n";
}
static std::string numbers(std::vector<int16_t> v) { return {reinterpret_cast<const char *>(v.data()), v.size() * 2}; }

static set loaded(const std::string & json);

static void distances()
{
	// 1 m wide, front edge at z = -1, 40 cm deep, from the floor to 30 cm: a stool
	const auto stool = box_at({0, 0, -1}, 1, 0.4, 0.3);
	CHECK(near(distance(stool, {0, 1.7, 0}), 1)); // the height doesn't matter
	CHECK(near(distance(stool, {0, 0, 0}), 1));
	CHECK(near(distance(stool, {0, 1.7, -1.2}), 0)); // above it
	CHECK(near(distance(stool, {0.8, 1.7, -0.6}), 0.5)); // corner: 30 and 40 cm
	const auto turned = box_at({0, 0, -1}, 1, 0.4, 0.3, 0, M_PI / 2); // reaches to -x now
	CHECK(near(distance(turned, {0, 0, 0}), 0.5) and near(distance(turned, {1, 0, -1}), 1));

	// The nearest of the head and both hands
	body who{{glm::vec3{0, 1.7, 0}, glm::vec3{0, 1, -0.4}, std::nullopt}};
	CHECK(near(distance(stool, who, 0.3), 0.6));
	who.parts[2] = {0, 1, -0.8};
	CHECK(near(distance(stool, who, 0.3), 0.2));
	CHECK(std::isinf(distance(stool, body{}, 0.3)));

	// A lamp, 2.1 to 2.3 m up. Walking below it is fine, reaching for it is not
	const auto lamp = box_at({0, 2.1, 0}, 0.4, 0.4, 0.2);
	who = {{glm::vec3{0, 1.7, 0}, glm::vec3{0, 1, 0}, std::nullopt}};
	CHECK(std::isinf(distance(lamp, who, 0.3)));
	who.parts[1] = {0, 1.85, 0.2};
	CHECK(near(distance(lamp, who, 0.3), 0.2));
	CHECK(near(distance(lamp, {{glm::vec3{0, 1.7, 0}}}, 0.5), 0)); // can be set
}

// Two floors on top of each other
static void floors()
{
	const auto below = box_at({0, 0, 0}, 2, 0.06, 2), above = box_at({0, 2.7, 0}, 2, 0.06, 2), step = box_at({0, 0.8, 0}, 1, 0.3, 0.2);
	const auto stand = [](float floor) { return body{{glm::vec3{0, floor + 1.6, 0}, glm::vec3{0, floor + 1, 0}, std::nullopt}}; };
	CHECK(near(distance(below, stand(0), 0.3), 0) and std::isinf(distance(above, stand(0), 0.3)));
	CHECK(std::isinf(distance(below, stand(2.7), 0.3)) and near(distance(above, stand(2.7), 0.3), 0));
	for (float y: {0.f, 0.8f, 1.f, 1.4f}) // a step stays while one stands on it or on the next ones
		CHECK(near(distance(step, stand(y), 0.3), 0));
	CHECK(near(distance(box_at({0, 0, 0}, 1, 1, 0.02), {{glm::vec3{0, 2.05, 0}}}, 0.3), 0)); // a carpet, for somebody tall
	CHECK(standing_on(1.6) == 0 and standing_on(1.95) == 0 and near(standing_on(4.3), 2.7));
}

// Until version 2, a wall marked upstairs was put on the floor below
static void old_walls()
{
	const auto one = [](const char * version, float y, float above, float below) {
		const auto s = loaded(std::string("{") + version + "\"room_boundaries\":[{\"name\":\"Wall\",\"room\":\"r\",\"kind\":\"wall\",\"x\":0,\"z\":0,\"yaw\":0,\"width\":1,\"depth\":0.04,\"y\":" + std::to_string(y) + ",\"above\":" + std::to_string(above) + ",\"below\":" + std::to_string(below) + "}]}");
		CHECK(s.boundaries.size() == 1);
		const auto & b = s.boundaries[0].box;
		return std::pair{b.origin.y - b.below, b.origin.y + b.above};
	};
	const auto is = [](std::pair<float, float> a, float low, float high) { return near(a.first, low) and near(a.second, high); };
	CHECK(is(one("", 1.2, 0.8, 1.2), 0, 2)); // downstairs
	CHECK(is(one("", 2.1, -0.1, 2.1), 0, 2)); // touched high up
	CHECK(is(one("", 3.8, -1.8, 3.8), 2.7, 4.7)); // upstairs
	CHECK(is(one("\"room_boundaries_version\":2,", 3.8, -1.8, 3.8), 0, 2)); // made that way on purpose
}

static void fading()
{
	auto room = known();
	set s;
	CHECK(not s.options.dots and not s.options.boundaries and not s.options.outline and s.options.suggestions); // off until chosen
	CHECK(s.add("Wall", boundary::shape::wall, box_at({0, 0, -1}, 2, 0.06, 2), room));
	auto & b = s.boundaries[0];
	const auto stand = [&](float z, int frames = 60, bool everything = false) { for (int i = 0; i < frames; ++i) s.update({{glm::vec3{0, 1.6, z}}}, room, 0.0139f, everything); return b.light; };
	CHECK(stand(-0.9) == 0); // off
	s.options.boundaries = true;
	CHECK(stand(0) == 0); // 1 m away
	CHECK(near(stand(-0.31), 0.25)); // 69 cm: starts
	CHECK(near(stand(-0.5), 0.5)); // halfway
	CHECK(near(stand(-0.7), 1) and near(stand(-1), 1));
	// Trembling at the limit: once it shows, it stays until 5 cm further out
	CHECK(stand(-0.28) > 0.2 and stand(-0.32) > 0.2);
	CHECK(stand(-0.24) == 0);
	CHECK(stand(-0.28) == 0);
	// Fast in, no jump
	CHECK(stand(-0.7, 1) < 0.2 and stand(-0.7, 10) == 1);
	CHECK(stand(1, 5) > 0.5 and stand(1, 30) == 0);
	b.enabled = false;
	CHECK(stand(-0.9) == 0 and stand(1, 60, true) == 1);
	b.enabled = true;
	room.place_valid = false; // at once, without fading
	CHECK(stand(-0.9, 1) == 0);
	room.place_valid = true;
	room.room = "another";
	CHECK(stand(-0.9) == 0);
}

// A box or boundary can have its own distance, or show always
static void own_distance()
{
	const auto room = known();
	set s;
	s.options.boundaries = true;
	CHECK(s.add("Wall", boundary::shape::wall, box_at({0, 0, -1}, 2, 0.06, 2), room));
	auto & b = s.boundaries[0];
	const auto stand = [&](float z) { for (int i = 0; i < 90; ++i) s.update({{glm::vec3{0, 1.6, z}}}, room, 0.0139f); return b.light; };
	CHECK(stand(0) == 0);
	b.from.how = shown_from::kind::own;
	b.from.own = 1.4;
	CHECK(near(stand(0), 0.5)); // twice the standard 70 and 30 cm: 100 is halfway from 140 to 60
	CHECK(near(stand(-0.5), 1) and stand(0.5) == 0);
	b.from.own = 0.3;
	CHECK(stand(-0.6) == 0 and stand(-0.75) > 0.2);
	b.from.how = shown_from::kind::always;
	CHECK(stand(20) == 1);
	b.enabled = false;
	CHECK(stand(20) == 0);

	std::vector<named_box> boxes(3);
	for (auto & x: boxes)
		x.box = box_at({0, 0.7, -1}, 1, 0.3, 0.2);
	boxes[1].from = {shown_from::kind::own, 1.2};
	boxes[2].from.how = shown_from::kind::always;
	const auto lights = [&](float z, int frames = 90, bool everything = false) { for (int i = 0; i < frames; ++i) update_boxes(boxes, {{glm::vec3{0, 1.6, z}}}, s.options, 0.0139f, everything); return std::array{boxes[0].light, boxes[1].light, boxes[2].light}; };
	CHECK((lights(3) == std::array{0.f, 0.f, 1.f}));
	CHECK((lights(0) == std::array{0.f, 1.f, 1.f}));
	CHECK((lights(-0.35) == std::array{1.f, 1.f, 1.f})); // fully, not by distance
	CHECK(lights(-0.27)[0] == 1 and lights(-0.23)[0] == 0 and lights(-0.27)[0] == 0); // no flicker at the limit
	s.options.show = 1.1; // the common setting moves those without their own
	CHECK((lights(0) == std::array{1.f, 1.f, 1.f}));
	CHECK((lights(3) == std::array{0.f, 0.f, 1.f}) and (lights(3, 90, true) == std::array{1.f, 1.f, 1.f}));
	CHECK(lights(3, 1)[0] > 0.9f); // it fades
}

static void rooms()
{
	const level_pose p1{0.5, {1, 0.1, -2}}, p2{-2, {0.3, -0.2, 1}};
	auto room = known(p1);
	set s;
	const auto desk = box_at({0.2, 0.7, -0.6}, 1.2, 0.6, 0.02, 0.7, 0.3);
	CHECK(s.add("Desk", boundary::shape::box, desk, room));
	// The headset starts with other coordinates and finds the room again
	auto want = desk;
	(p2 * p1.inverse()).move(want);
	auto got = s.boundaries[0].box;
	p2.move(got);
	CHECK(glm::distance(got.origin, want.origin) < 1e-3 and near(got.yaw, want.yaw));
	CHECK(s.add("Desk", boundary::shape::box, desk, room)->name == "Desk 2");

	// A new recording becomes the saved room: its coordinates are those of the headset now
	room.place = p2;
	s.room_saved("new", room);
	CHECK(s.boundaries[0].room == "new" and glm::distance(s.boundaries[0].box.origin, want.origin) < 1e-3);
	// The place of the old room was not known: they can't move along
	room.room = "new";
	room.place_valid = false;
	s.room_saved("newer", room);
	CHECK(s.boundaries[0].room == "new");
	CHECK(not s.add("Desk", boundary::shape::box, desk, room));

	room.place_valid = true;
	CHECK(not s.add("Bad", boundary::shape::box, box_at({0, 0, 0}, 0, 0, 0), room));
	while (s.add("X", boundary::shape::box, desk, room))
		;
	CHECK(s.boundaries.size() == max_boundaries);
	s.selected = 0;
	s.remove_current();
	CHECK(s.boundaries.size() == max_boundaries - 1 and s.current());
	while (s.current())
		s.remove_current();
	CHECK(s.boundaries.empty());
}

static set loaded(const std::string & json)
{
	simdjson::dom::parser parser;
	simdjson::dom::element root;
	CHECK(not parser.parse(json).get(root));
	set s;
	s.load(root);
	return s;
}

static void settings_file()
{
	auto room = known();
	set s;
	s.options = {.dots = true, .outline = true, .suggestions = false, .show = 1.2, .outline_range = 5};
	s.add("A \"name\"", boundary::shape::edge, box_at({1, 0.7, -2}, 1.5, 0.04, 0.02, 0.02, 1), room);
	s.boundaries[0].enabled = false;
	s.boundaries[0].from = {shown_from::kind::own, 1.7};
	std::stringstream json;
	json << "{\"a\":1";
	s.save(json);
	json << "}";
	const auto t = loaded(json.str());
	CHECK(t.options.dots and not t.options.boundaries and t.options.outline and not t.options.suggestions and near(t.options.show, 1.2) and near(t.options.outline_range, 5));
	CHECK(t.boundaries.size() == 1);
	const auto & b = t.boundaries.at(0);
	CHECK(b.name == "A \"name\"" and b.room == "r" and b.kind == boundary::shape::edge and not b.enabled and near(b.box.width, 1.5) and near(b.box.yaw, 1) and near(b.box.origin.z, -2) and b.box.front == 0);
	CHECK(b.from.how == shown_from::kind::own and near(b.from.own, 1.7));

	// From an older version, and damaged ones
	CHECK(loaded("{\"a\":1}").boundaries.empty() and not loaded("{\"a\":1}").any());
	const auto odd = loaded(R"({"room_guard":{"dots":"yes","show":-5,"full":"x"},"room_boundaries":[{"name":3,"x":1e30,"width":1,"depth":1},{"width":1,"depth":1,"above":1},7]})");
	CHECK(not odd.options.dots and near(odd.options.show, 0.1) and near(odd.options.full, 0.3));
	CHECK(odd.boundaries.size() == 1);
	CHECK(odd.boundaries.at(0).from.how == shown_from::kind::standard); // from before there was a choice
}

static void trusting()
{
	const glm::vec3 here{0, 1.6, 0};
	trust t;
	CHECK(not t()); // not known at the start
	double now = 100;
	const auto run = [&](std::optional<glm::vec3> head, double seconds, uint32_t changes = 0) { for (double end = now + seconds; now < end; now += 0.0139) t.update(now, changes, head); return t(); };
	run(here, 1);
	t.found();
	CHECK(run(here, 5));
	// A quick step is no jump
	for (int i = 0; i < 72; ++i, now += 0.0139)
		t.update(now, 0, here + glm::vec3{i * 0.04f, 0, 0});
	CHECK(t());
	CHECK(not run(here + glm::vec3{6, 0, 0}, 0.1));
	t.found();
	CHECK(not run(here + glm::vec3{6, 0, 0}, 0.1, 1)); // the headset says that its coordinates changed
	t.found();
	CHECK(run(std::nullopt, 1, 1) and run(here + glm::vec3{6, 0, 0}, 1, 1)); // lost for a moment
	CHECK((run(std::nullopt, 4, 1), not run(here + glm::vec3{6, 0, 0}, 0.1, 1)));
	t.found();
	now += 600; // taken off, and put on again at the same place, or further away
	CHECK(run(here + glm::vec3{6.5, 0, 0}, 1, 1));
	now += 600;
	CHECK(not run(here + glm::vec3{12, 0, 0}, 1, 1));
}

static void floor_plan()
{
	const std::string body = numbers({1000, 1500, -2000, 0, 530, 0, 400, 530, 0});
	const std::string more = R"(,"suggestions":[{"name":"Wall 1","kind":"wall","x":1,"z":-2,"yaw":0.5,"width":3,"depth":0.06,"height":2.4},{"name":"Bad","kind":"box","width":1}])";
	const std::string good = head(1, 1, more) + body;
	auto p = plan::parse(good);
	CHECK(p and p->room == "r" and near(p->floor, 0.5) and p->dots.size() == 1 and near(p->dots[0].z, -2) and p->lines.size() == 1 and near(p->lines[0][1].x, 0.4));
	CHECK(p and p->suggestions.size() == 1 and p->suggestions[0].kind == boundary::shape::wall and near(p->suggestions[0].box.origin.y, 0.5) and near(p->suggestions[0].box.above, 2.4));
	for (size_t n = 0; n < good.size(); ++n)
		CHECK(not plan::parse(std::span(good.data(), n)));
	CHECK(not plan::parse(good + "x"));
	CHECK(not plan::parse(head(-1, 0)) and not plan::parse(head(2'000'000'000, 0)) and not plan::parse(head(40'001, 0) + std::string(40'001 * 6, 0)));
	CHECK(not plan::parse(std::string("{\"version\":2,\"room\":\"r\",\"dots\":0,\"lines\":0}\n")) and plan::parse(head(0, 0)));
	if (p)
	{
		auto accepted = p->suggestions[0];
		accepted.box.origin.x += 0.05;
		accepted.room = "other";
		p->drop_known({accepted});
		CHECK(p->suggestions.size() == 1);
		accepted.room = "r";
		p->drop_known({accepted});
		CHECK(p->suggestions.empty());
	}
}

static void drawing()
{
	std::vector<glm::vec3> dots;
	for (int i = 0; i < 40'000; ++i)
		dots.push_back({(i % 200) * 0.04f - 4, 1, (i / 200) * 0.04f - 4});
	const dot_grid g(dots);
	CHECK(g.sorted.size() == dots.size());
	const body who{{glm::vec3{0.3, 1.6, -1}, glm::vec3{3.9, 1, 3.9}, std::nullopt}};
	size_t count = 0, inside = 0, all = 0;
	const auto close = [&](glm::vec3 p) { return std::hypot(p.x - 0.3f, p.z + 1) < 0.7f or std::hypot(p.x - 3.9f, p.z - 3.9f) < 0.7f; };
	for (const auto & [first, n]: g.near(who, 0.7))
		for (uint32_t i = first; i < first + n; ++i, ++count)
			inside += close(g.sorted.at(i));
	for (const auto & p: dots)
		all += close(p);
	CHECK(inside == all and count < 6000);
	count = 0;
	for (const auto & [first, n]: g.near(who, 50))
		count += n;
	CHECK(count <= dot_grid::max_drawn and count > dot_grid::max_drawn / 2);
	CHECK(g.near(body{}, 1).empty() and dot_grid(std::vector<glm::vec3>{}).near(who, 1).empty());

	std::vector<mark> m;
	const auto wall = box_at({0, 0, -1}, 4, 0.06, 2.4, 0, 0.7);
	draw(m, wall, colour(1, 0, 0));
	CHECK(m.size() > 100 and m.size() < 600);
	for (const auto & x: m)
	{
		CHECK(distance(wall, x.a) < 1e-3 and x.a.y > -1e-3 and x.a.y < 2.401);
		CHECK(x.a != x.b); // this would be a dot
	}
	CHECK(colour(1, 0, 0) == 0xff0000ff);
}

static void moving_about()
{
	// A minute at 72 pictures a second. Returns for how long it was seen as moving
	const auto run = [](motion & m, double from, double seconds, auto && place, float hold = 0) {
		int n = 0;
		const int all = seconds * 72;
		for (int i = 0; i < all; ++i)
		{
			const double t = from + i / 72.;
			m.update(t, place(t - from), 0.25);
			n += m(t, hold);
		}
		return n / 72.;
	};
	const glm::vec3 seat{1, 1.1, 2};
	const auto sit = [&](double t) { return seat + glm::vec3(0.06 * std::sin(t * 2), 0.01 * std::sin(t * 5), 0.05 * std::sin(t * 1.3)); };
	const auto look = [&](double t) { return seat + glm::vec3(0.03 * std::sin(t * 9), 0, 0); }; // shaking the head: fast, but back at once
	const auto walk = [&](double t) { return seat + glm::vec3(0.6 * t, 0, 0); };
	const auto sneak = [&](double t) { return seat + glm::vec3(0.1 * t, 0, 0); };
	const auto rise = [&](double t) { return seat + glm::vec3(0, std::min(0.5 * t, 0.5), 0); };
	{
		motion m;
		CHECK(run(m, 0, 60, sit) == 0 and run(m, 60, 10, look) == 0);
	}
	{
		motion m;
		CHECK(run(m, 0, 4, walk) > 3.4);
	}
	{
		motion m;
		CHECK(run(m, 0, 1, rise) > 0.4);
	}
	{
		motion m;
		CHECK(run(m, 0, 4, sneak) == 0 and run(m, 4, 20, sneak, 5) > 14); // every half metre counts
	}
	motion m;
	run(m, 0, 2, walk);
	CHECK(m(2 + 24, 25) and not m(2 + 26, 25)); // stays for the time that was set
	run(m, 60, 1, [&](double) { return std::optional<glm::vec3>{}; });
	CHECK(not m(61, 25));
	m.wake(70);
	CHECK(m(80, 25) and not m(96, 25));

	set s;
	box_set room;
	s.options.moving_only = true;
	s.moving = false;
	for (int i = 0; i < 100; ++i)
		s.update({}, room, 0.02);
	CHECK(s.awake == 0);
	s.update({}, room, 0.02, true); // the page shows everything
	CHECK(s.awake > 0);
	s.options.moving_only = false;
	for (int i = 0; i < 10; ++i)
		s.update({}, room, 0.02);
	CHECK(s.awake == 1);
}

int main()
{
	moving_about();
	distances();
	floors();
	old_walls();
	fading();
	own_distance();
	rooms();
	settings_file();
	trusting();
	floor_plan();
	drawing();
	std::cout << (failures ? "FAILED\n" : "ok\n");
	return failures != 0;
}
