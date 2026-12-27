// Checks client/box_set.*: layouts, boxes that follow the room, and the settings file
// See tools/test-boxes.sh
#include "box_set.h"
#include <cstdio>
#include <random>
#include <simdjson.h>
#include <sstream>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; printf("line %d: %s\n", __LINE__, #x); } } while (0)

static std::mt19937 rng(1);
static float rnd(float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); }
static level_pose some_pose() { return {rnd(-3, 3), {rnd(-4, 4), rnd(-1, 1), rnd(-4, 4)}}; }
static passthrough_box some_box() { return {.origin = {rnd(-2, 2), rnd(0, 2), rnd(-2, 2)}, .yaw = rnd(-3, 3), .width = rnd(.2, 2), .depth = rnd(.1, 1), .above = rnd(0, 1)}; }
static bool near(const passthrough_box & a, const passthrough_box & b)
{
	return glm::distance(a.origin, b.origin) < 1e-4 and std::abs(std::remainder(a.yaw - b.yaw, 2 * M_PI)) < 1e-4 and std::abs(a.width - b.width) < 1e-4 and std::abs(a.depth - b.depth) < 1e-4 and std::abs(a.above - b.above) < 1e-4;
}
static passthrough_box at(const level_pose & p, passthrough_box b) { p.move(b); return b; }

static box_set reload(const box_set & s, const std::string & before = "\"x\":1")
{
	std::stringstream json;
	json << "{" << before;
	s.save(json);
	json << "}";
	simdjson::dom::parser parser;
	simdjson::dom::element root;
	box_set res;
	CHECK(not parser.parse(json.str()).get(root));
	res.load(root);
	return res;
}

int main()
{
	for (int n = 0; n < 200; ++n)
	{
		const auto a = some_pose(), b = some_pose();
		const auto x = some_box();
		CHECK(near(at(a * b, x), at(a, at(b, x))));
		CHECK(near(at(a.inverse(), at(a, x)), x));

		// Things in the real room, in room coordinates. The headset sees the room at p1, then p2, then p3
		const auto piano = some_box(), desk = some_box(), shelf = some_box();
		const auto p1 = some_pose(), p2 = some_pose(), p3 = some_pose();

		// From piano11: one box, somewhere. The first find puts it in place
		box_set s;
		s.load_single(some_box());
		CHECK(s.boxes().size() == 1 and s.boxes()[0].piano and s.boxes()[0].name == "Piano");
		const float above = s.boxes()[0].box.above;
		CHECK(s.found("r", p1, at(p1, piano)).empty());
		passthrough_box want = piano;
		want.above = above; // the space above the keys is a setting of the app
		CHECK(near(s.boxes()[0].box, at(p1, want)));

		// A second one, marked while the room is known
		CHECK(s.add("Desk", at(p1, desk)));
		CHECK(not s.boxes()[1].piano);
		CHECK(s.add_layout());
		CHECK(s.boxes().size() == 2);

		// The app restarts and the coordinates are different: everything follows, in both layouts
		s.boxes()[1].from = {shown_from::kind(n % 3), 1.25};
		s = reload(s);
		CHECK(not s.place_valid);
		CHECK(s.boxes()[1].from.how == shown_from::kind(n % 3) and s.boxes()[1].from.own == 1.25f and s.boxes()[0].from.how == shown_from::kind::standard);
		CHECK(s.found("r", p2, at(p2, piano)).empty());
		for (const auto & l: s.layouts)
		{
			CHECK(near(l.boxes[0].box, at(p2, want)));
			CHECK(near(l.boxes[1].box, at(p2, desk)));
		}

		// The coordinates jump while the app runs. A box marked after that, before the next find, is right as it is
		s.coordinates_changed();
		CHECK(s.add("Shelf", at(p3, shelf)));
		CHECK(s.found("r", p3, at(p3, piano)).empty());
		CHECK(near(s.boxes()[2].box, at(p3, shelf)));
		CHECK(near(s.boxes()[1].box, at(p3, desk)));
		CHECK(s.found("r", p1, at(p1, piano)).empty()); // and follows from then on
		CHECK(near(s.boxes()[2].box, at(p1, shelf)));

		// Marked in coordinates that are gone before the room was found: say so, and leave it
		s.coordinates_changed();
		const auto lost = some_box();
		s.set_box(s.boxes()[2], lost);
		s.coordinates_changed();
		const auto unsure = s.found("r", p2, at(p2, piano));
		CHECK(unsure.size() == 1 and unsure[0] == "Shelf");
		CHECK(near(s.boxes()[2].box, lost));
		CHECK(near(s.boxes()[1].box, at(p2, desk)));

		// The piano was moved for good, by hand
		s.set_box(s.boxes()[0], at(p2, shelf));
		CHECK(s.found("r", p3, at(p3, piano)).empty());
		CHECK(near(s.boxes()[0].box, at(p3, shelf)));

		// The room itself was corrected by hand
		const level_pose by{rnd(-.1, .1), {rnd(-.1, .1), 0, rnd(-.1, .1)}};
		s.moved_by_hand(by);
		CHECK(near(s.boxes()[1].box, at(by, at(p3, desk))));
		s.found("r", p1, at(p1, piano));
		CHECK(near(s.boxes()[1].box, at(p1, desk)));

		// Another room is saved, in the coordinates of that day
		s.room_saved("q");
		s = reload(s);
		CHECK(s.found("q", p2, at(p2, piano)).empty());
		CHECK(near(s.boxes()[1].box, at(p2, at(p1, desk))));

		// An older recorder only sends the piano
		s = reload(s);
		CHECK(s.found("", std::nullopt, at(p3, piano)).size() >= 1);
		CHECK(near(s.boxes()[0].box, [&] { auto w = at(p3, piano); w.above = s.boxes()[0].box.above; return w; }()));

		// Nothing is known yet: the piano appears
		box_set empty;
		CHECK(empty.found("r", p1, at(p1, piano)).empty() and empty.boxes().size() == 1 and near(empty.boxes()[0].box, at(p1, piano)));
	}

	for (int n = 0; n < 200; ++n)
	{ // shared with the PC, in room coordinates: the same wherever the headset has the room
		box_set s;
		const auto p1 = some_pose(), p2 = some_pose();
		const auto piano = some_box(), desk = some_box();
		CHECK(s.shared().empty());
		s.found("r", p1, at(p1, piano));
		s.add("De\"sk", at(p1, desk));
		simdjson::dom::parser parser;
		simdjson::dom::element root;
		for (const auto & p: {p1, p2})
		{
			s.found("r", p, at(p, piano));
			CHECK(not parser.parse(s.shared()).get(root));
			simdjson::dom::array boxes;
			CHECK(not root["boxes"].get(boxes) and boxes.size() == 2 and root["room"].get_string().value() == "r");
			auto b = boxes.at(1);
			CHECK(b["name"].get_string().value() == "De\"sk" and not b["piano"].get_bool().value() and boxes.at(0)["piano"].get_bool().value());
			CHECK(std::abs(b["x"].get_double().value() - desk.origin.x) < 2e-3 and std::abs(b["z"].get_double().value() - desk.origin.z) < 2e-3 and std::abs(std::remainder(b["yaw"].get_double().value() - desk.yaw, 2 * M_PI)) < 2e-3 and std::abs(b["above"].get_double().value() - desk.above) < 2e-3);
		}
		auto got = box_set::parse_shared("77 0.5 1.25 -2 0.3 0.6 0.05 0.34 Left monitor", 77);
		CHECK(got and got->name == "Left monitor");
		CHECK(s.add_shared(*got) and not s.add_shared(*got));
		CHECK(near(s.boxes()[2].box, at(p2, got->box)) and not s.boxes()[2].piano);
		s.found("r", p1, at(p1, piano));
		CHECK(near(s.boxes()[2].box, at(p1, got->box)));
		s.coordinates_changed();
		got->name = "Other";
		CHECK(s.shared().empty() and not s.add_shared(*got));
	}
	for (const char * bad: {"", "78 0 0 0 0 1 1 1 a", "77 0 0 0 0 1 1 1", "77 0 0 0 0 1 1 1 ", "77 nan 0 0 0 1 1 1 a", "77 0 0 0 0 0 1 1 a", "77 0 0 0 0 1 1 99 a", "77 0 0 900 0 1 1 1 a", "77 0 0 0"})
		CHECK(not box_set::parse_shared(bad, 77));
	{
		box_set s; // a full layout stays under the length limit of the log
		s.found("20260101-120000", level_pose{}, some_box());
		while (s.add(std::string(60, 'n'), some_box()))
			;
		CHECK(s.boxes().size() == box_set::max_boxes and s.shared().size() < 3000);
	}

	{ // limits, names, removing
		box_set s;
		for (size_t i = 0; i < box_set::max_boxes; ++i)
			CHECK(s.add("Desk", some_box()));
		CHECK(not s.add("Desk", some_box()));
		CHECK(s.boxes()[0].name == "Desk" and s.boxes()[1].name == "Desk 2" and s.boxes()[7].name == "Desk 8" and s.boxes().size() > box_set::max_drawn);
		CHECK(s.free_name("Desk 2", &s.boxes()[1]) == "Desk 2");
		s.selected = 0;
		s.remove_current();
		CHECK(s.boxes().size() == box_set::max_boxes - 1 and s.boxes()[0].piano and s.piano());
		while (s.current())
			s.remove_current();
		CHECK(not s.piano() and not s.any_visible());
		while (s.add_layout())
			;
		CHECK(s.layouts.size() == box_set::max_layouts);
		while (s.layouts.size() > 1)
			s.remove_layout();
		s.remove_layout();
		CHECK(s.layouts.size() == 1);
		s = reload(s); // all boxes removed: must not bring back the one of piano11
		s.load_single(some_box());
		CHECK(s.boxes().empty());
	}

	{ // settings file: everything comes back, broken parts don't stop the rest
		box_set s;
		s.add("A \"quoted\" \\ name", some_box())->one_sided = true;
		s.add("Desk", some_box())->enabled = false;
		s.add_layout();
		s.add("Bad", some_box())->box.above = INFINITY;
		s.active = 1;
		auto t = reload(s);
		CHECK(t.layouts.size() == 2 and t.active == 1 and t.layouts[0].boxes.size() == 2 and t.layouts[1].boxes.size() == 2);
		CHECK(t.boxes()[0].name == s.boxes()[0].name and t.boxes()[0].one_sided and t.boxes()[0].enabled and not t.boxes()[1].enabled and near(t.boxes()[1].box, s.boxes()[1].box));

		simdjson::dom::parser parser;
		simdjson::dom::element root;
		box_set u;
		CHECK(not parser.parse(std::string(R"({"box_layouts":[{"name":5,"boxes":[{"x":"no","width":1,"depth":1},7,{"width":0}]},{}],"box_layout":99,"box_room":{"yaw":1}})")).get(root));
		u.load(root);
		CHECK(u.layouts.size() == 2 and u.layouts[0].boxes.size() == 1 and u.layout().boxes.empty() and u.room.empty());
		CHECK(not parser.parse(std::string(R"({"box_x":1})")).get(root));
		box_set old;
		old.load(root);
		old.load_single(some_box());
		CHECK(old.boxes().size() == 1);
	}

	for (int n = 0; n < 500; ++n)
	{ // one-sided: seen from the front, not from behind
		named_box b{.one_sided = true, .box = some_box()};
		const auto v = b.box.get_volume();
		const auto there = [&](float z) { return v.center + glm::transpose(v.to_box) * glm::vec3{rnd(-3, 3), rnd(-1, 1), z}; };
		CHECK(b.visible_from(there(v.half.z + 1)));
		CHECK(b.visible_from(v.center));
		CHECK(b.visible_from(there(-v.half.z - 0.015f))); // a little past the limit
		CHECK(not b.visible_from(there(-v.half.z - 0.03f)));
		CHECK(not b.visible_from(there(-v.half.z + 0.015f)));
		CHECK(b.visible_from(there(-v.half.z + 0.03f)));
		b.one_sided = false;
		CHECK(b.visible_from(there(-5)));
	}
	printf("%d failures\n", failures);
	return failures != 0;
}
