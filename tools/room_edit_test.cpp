// Test of editing by pointing (client/room_edit.h), run by tools/test-boxes.sh

#include "room_edit.h"

#include <cstdio>
#include <cstdlib>

using namespace room_edit;

#define CHECK(x) do { if (not(x)) { std::printf("line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static bool near(float a, float b, float tolerance = 1e-3)
{
	return std::abs(a - b) <= tolerance;
}
static bool near(glm::vec3 a, glm::vec3 b, float tolerance = 1e-3)
{
	return glm::distance(a, b) <= tolerance;
}
static ray from_to(glm::vec3 a, glm::vec3 b)
{
	return {a, glm::normalize(b - a)};
}
// 1 m wide, 40 cm deep, from 0.5 m below to 0.3 m above its front edge
static passthrough_box thing(float yaw = 0)
{
	return {.origin = {0.2, 1, -2}, .yaw = yaw, .width = 1, .depth = 0.4, .above = 0.3, .below = 0.5, .front = 0, .sides = 0};
}
// Drags a handle until the ray goes through `to`
static passthrough_box pull(const passthrough_box & b, shape s, handle h, glm::vec3 eye, glm::vec3 to)
{
	const auto p = handle_position(b, s, h);
	const auto r = from_to(eye, p);
	return drag::begin(b, s, h, glm::distance(eye, p), r).move(s, from_to(eye, to), b);
}

static void hitting()
{
	const auto b = thing();
	auto h = hit(b, {{0.2, 1, 0}, {0, 0, -1}});
	CHECK(h and near(h->first, 2) and not h->second);
	CHECK(not hit(b, {{0.2, 1, 0}, {0, 0, 1}})); // behind
	CHECK(not hit(b, {{0.2, 1.4, 0}, {0, 0, -1}})); // over it
	h = hit(b, {{0.2, 1, -2.1}, {0, 0, -1}}); // from inside: the way out
	CHECK(h and near(h->first, 0.3) and h->second);
	auto edge = b;
	edge.above = edge.below = 0.005;
	CHECK(hit(edge, {{0.2, 1.02, 0}, {0, 0, -1}})); // a thin line can be hit
	for (float yaw: {0.7f, -2.f})
	{
		const auto t = thing(yaw);
		CHECK(hit(t, from_to({0, 1.6, 0.5}, t.get_volume().center)));
	}
}

static void picking()
{
	for (shape s: {shape::cutout, shape::box, shape::wall, shape::edge})
		for (float yaw: {0.f, 0.5f, -1.2f})
			for (handle h: handles(s))
			{
				const auto b = thing(yaw);
				const glm::vec3 eye{0.1, 2.2, 0.3}, p = handle_position(b, s, h);
				CHECK(pick_handle(b, s, from_to(eye, p)).first == h);
				CHECK(near(pick_handle(b, s, from_to(eye, p)).second, glm::distance(eye, p)));
			}
	CHECK(pick_handle(thing(), shape::box, from_to({0, 1.6, 0}, {3, 1, -2})).first == handle::none);
}

static void sides()
{
	const glm::vec3 eye{0.3, 1.9, 0.2};
	for (float yaw: {0.f, 0.4f, -0.8f})
	{
		const auto b = thing(yaw);
		const glm::mat3 m = turn(yaw);
		const auto others = [&](const passthrough_box & r, handle moved) {
			for (handle h: {handle::left, handle::right, handle::front, handle::back, handle::top, handle::bottom})
			{
				// The opposite side stays where it is. Compare along its own direction only
				const bool opposite = (int(h) - 2) / 2 == (int(moved) - 2) / 2 and h != moved;
				if (opposite)
				{
					const glm::vec3 d = m * (int(h) < 4 ? glm::vec3{1, 0, 0} : int(h) < 6 ? glm::vec3{0, 0, 1} : glm::vec3{0, 1, 0});
					CHECK(near(glm::dot(d, handle_position(r, shape::box, h) - handle_position(b, shape::box, h)), 0));
				}
			}
		};
		const auto by = [&](handle h, glm::vec3 d) { auto r = pull(b, shape::box, h, eye, handle_position(b, shape::box, h) + m * d); others(r, h); return r; };
		CHECK(near(by(handle::right, {0.3, 0, 0}).width, 1.3) and near(by(handle::left, {-0.3, 0, 0}).width, 1.3));
		CHECK(near(by(handle::right, {-0.3, 0, 0}).width, 0.7));
		CHECK(near(by(handle::front, {0, 0, 0.2}).depth, 0.6) and near(by(handle::back, {0, 0, -0.2}).depth, 0.6));
		CHECK(near(by(handle::top, {0, 0.25, 0}).above, 0.55) and near(by(handle::bottom, {0, -0.25, 0}).below, 0.75));
		// Never inside out
		CHECK(by(handle::right, {-3, 0, 0}).valid() and by(handle::back, {0, 0, 3}).valid() and by(handle::front, {0, 0, -3}).valid());
		const auto flat = by(handle::top, {0, -3, 0});
		CHECK(flat.above + flat.below > 0.01f);
	}
	// Looking along the line says nothing: it keeps the last result
	const auto b = thing();
	const auto p = handle_position(b, shape::box, handle::front);
	const auto d = drag::begin(b, shape::box, handle::front, 1, {p + glm::vec3{0, 0, 1}, {0, 0, -1}});
	auto last = b;
	last.depth = 0.77;
	CHECK(near(d.move(shape::box, {p + glm::vec3{0, 0, 1}, {0, 0, -1}}, last).depth, 0.77));
}

static void moving()
{
	const auto b = thing(0.3);
	const glm::vec3 eye{0, 1.6, 0}, p = b.get_volume().center;
	const auto d = drag::begin(b, shape::cutout, handle::body, glm::distance(eye, p), from_to(eye, p));
	const ray r{eye + glm::vec3{0.2, 0.1, -0.3}, from_to(eye, p).dir}; // the hand moves, everything follows
	auto m = d.move(shape::cutout, r, b);
	CHECK(near(m.origin, b.origin + glm::vec3{0.2, 0.1, -0.3}) and near(m.yaw, 0.3) and near(m.width, 1));
	m = d.move(shape::box, r, b); // stays on the floor
	CHECK(near(m.origin, b.origin + glm::vec3{0.2, 0, -0.3}));
	// The stick turns it around the place where it is held
	auto t = d;
	t.turned = 0.5;
	m = t.move(shape::cutout, from_to(eye, p), b);
	CHECK(near(m.yaw, 0.8) and near(m.get_volume().center, p));
	// and moves it along the ray
	t = d;
	t.reach += 0.5;
	CHECK(near(t.move(shape::cutout, from_to(eye, p), b).get_volume().center, p + from_to(eye, p).dir * 0.5f));
}

static void walls()
{
	const auto b = thing(0.6);
	const auto [l, r] = ends(b);
	CHECK(near(glm::distance(l, r), 1));
	auto same = between(b, l, r);
	CHECK(near(same.origin, b.origin) and near(same.yaw, b.yaw) and near(same.width, 1));
	const glm::vec3 eye{0.1, 1.6, 0.2};
	const auto m = pull(b, shape::wall, handle::right, eye, handle_position(b, shape::wall, handle::right));
	CHECK(near(m.origin, b.origin) and near(m.width, 1));
	// One end moves with the controller, the other one stays
	const auto p = handle_position(b, shape::wall, handle::left);
	const auto d = drag::begin(b, shape::wall, handle::left, glm::distance(eye, p), from_to(eye, p));
	const auto n = d.move(shape::wall, {eye + glm::vec3{-0.4, 0.3, 0.2}, from_to(eye, p).dir}, b);
	CHECK(near(ends(n).second, r) and near(ends(n).first, l + glm::vec3{-0.4, 0, 0.2}));
	CHECK(near(n.above, b.above) and near(n.depth, b.depth));
	// Not shorter than allowed: it stays as it was
	CHECK(near(between(b, l, l + glm::vec3{0.01, 0, 0}).width, 1));
}

int main()
{
	hitting();
	picking();
	sides();
	moving();
	walls();
	std::puts("ok");
}
