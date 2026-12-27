// Checks the geometry of client/passthrough_box.h and the ray test of client/shaders/reprojection.glsl
// g++ -std=c++20 -Iclient tools/passthrough_box_test.cpp -o /tmp/box_test && /tmp/box_test
#include "passthrough_box.h"
#include <cstdio>
#include <cstdlib>
#include <random>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; printf("line %d: %s\n", __LINE__, #x); } } while (0)

// Same as box_coverage() in the shader, without the soft edge
static bool covered(const passthrough_box::uniform & u, float x, float y)
{
	glm::vec3 dir = glm::vec3(u.dx) * x + glm::vec3(u.dy) * y + glm::vec3(u.d0);
	for (int i = 0; i < 3; ++i)
		if (std::abs(dir[i]) < 1e-6f)
			dir[i] = 1e-6f;
	glm::vec3 inv = 1.0f / dir, eye = u.eye;
	glm::vec3 t1 = (-1.0f - eye) * inv, t2 = (1.0f - eye) * inv;
	glm::vec3 n = glm::min(t1, t2), f = glm::max(t1, t2);
	float tn = std::max({n.x, n.y, n.z}), tf = std::min({f.x, f.y, f.z});
	return tf > 0 and tf > tn;
}

int main()
{
	std::mt19937 rng(1);
	auto rnd = [&](float a, float b) { return std::uniform_real_distribution<float>(a, b)(rng); };
	int hits = 0, misses = 0, out_of_view = 0;

	for (int n = 0; n < 2000; ++n)
	{
		// A keyboard somewhere in the room, any orientation
		const float yaw = rnd(-3.1, 3.1), w = rnd(0.3, 1.5), d = rnd(0.1, 0.5);
		const glm::mat3 R = glm::mat3_cast(glm::angleAxis(yaw, glm::vec3{0, 1, 0}));
		const glm::vec3 c{rnd(-2, 2), rnd(0.5, 1.2), rnd(-2, 2)};
		const glm::vec3 left = c + R * glm::vec3{-w / 2, 0, 0}, right = c + R * glm::vec3{w / 2, 0, 0};
		const glm::vec3 back = c + R * glm::vec3{rnd(-w / 2, w / 2), rnd(-.05, .05), -d};
		passthrough_box margins{.above = rnd(0, .5), .below = rnd(0, .3), .front = rnd(0, .3), .sides = rnd(0, .3)};

		const auto box = passthrough_box::from_points(left, right, back, margins);
		const auto swapped = passthrough_box::from_points(right, left, back, margins);
		CHECK(std::abs(box.width - w) < 1e-3 and std::abs(box.depth - d) < 1e-3);
		CHECK(std::abs(std::remainder(box.yaw - yaw, 2 * M_PI)) < 1e-3);
		CHECK(std::abs(std::remainder(box.yaw - swapped.yaw, 2 * M_PI)) < 1e-3);

		// No depth yet, as when marking the second corner: hand jitter must not flip the box
		const glm::vec3 jitter{rnd(-1e-5, 1e-5), rnd(-1e-5, 1e-5), rnd(-1e-5, 1e-5)};
		const auto flat = passthrough_box::from_points(left, right, right, margins);
		const auto flat2 = passthrough_box::from_points(left, right + jitter, right + jitter, margins);
		CHECK(std::abs(std::remainder(flat.yaw - yaw, 2 * M_PI)) < 1e-3);
		CHECK(std::abs(std::remainder(flat2.yaw - yaw, 2 * M_PI)) < 1e-3);

		// Independent description of the box, in piano axes
		const glm::vec3 lo{-w / 2 - margins.sides, -margins.below, -d}, hi{w / 2 + margins.sides, margins.above, margins.front};

		const glm::quat q = glm::normalize(glm::quat(rnd(-1, 1), rnd(-1, 1), rnd(-1, 1), rnd(-1, 1)));
		const glm::vec3 eye = c + glm::vec3{rnd(-1.5, 1.5), rnd(-.5, 1), rnd(-1.5, 1.5)};
		// asymmetric field of view, like a real eye
		const float tl = -1.1, tr = 0.9, tu = 0.95, td = -1.15;
		const auto u = box.get_uniform(passthrough_box::mode::cutout, q, eye, tl, tr, tu, td);

		auto project = [&](glm::vec3 p, glm::vec2 & ndc) {
			const glm::vec3 v = glm::transpose(glm::mat3_cast(q)) * (p - eye);
			if (v.z > -0.01)
				return false;
			const float tx = v.x / -v.z, ty = v.y / -v.z;
			ndc = {2 * (tx - tl) / (tr - tl) - 1, 2 * (ty - tu) / (td - tu) - 1};
			return std::abs(ndc.x) < 1 and std::abs(ndc.y) < 1;
		};

		out_of_view += not passthrough_box::in_view(u);
		for (int k = 0; k < 50; ++k)
		{
			// Points in the box must be cut out
			glm::vec2 ndc;
			const glm::vec3 in{rnd(lo.x, hi.x), rnd(lo.y, hi.y), rnd(lo.z, hi.z)};
			if (project(c + R * in, ndc))
			{
				++hits;
				CHECK(covered(u, ndc.x, ndc.y));
				CHECK(passthrough_box::in_view(u));
			}

			// Rays that never enter the box must not: march along the ray
			const glm::vec2 any{rnd(-1, 1), rnd(-1, 1)};
			const glm::vec3 dir = glm::mat3_cast(q) * glm::vec3{tl + (any.x + 1) / 2 * (tr - tl), tu + (any.y + 1) / 2 * (td - tu), -1};
			bool enters = false, near_edge = false;
			for (float t = 0; t < 6; t += 0.004)
			{
				const glm::vec3 p = glm::transpose(R) * (eye + dir * t - c);
				enters |= glm::all(glm::greaterThan(p, lo)) and glm::all(glm::lessThan(p, hi));
				near_edge |= glm::all(glm::greaterThan(p, lo - .01f)) and glm::all(glm::lessThan(p, hi + .01f));
			}
			if (enters)
			{
				CHECK(covered(u, any.x, any.y));
				CHECK(passthrough_box::in_view(u));
			}
			else if (not near_edge)
			{
				++misses;
				CHECK(not covered(u, any.x, any.y));
			}
		}
	}
	for (int i = 0; i < 1000; ++i)
		CHECK(not covered(passthrough_box::nothing(), rnd(-1, 1), rnd(-1, 1)));
	passthrough_box::uniforms all;
	CHECK(not all.active());
	for (int i = 0; i < 12; ++i)
		all.add({.dx = {0, 0, 0, 1}, .eye = {float(i), 0, 0, 0}});
	CHECK(all.active() and all.extra_count == 7 and all.first.eye.x == 0 and all.extra[6].eye.x == 7);

	using box = passthrough_box;
	for (int best: {5, 10, 20})
		CHECK(box::match_shown(-1, best) == 0 and box::match_shown(0, best) == 0 and box::match_shown(2000, best) == 0 and box::match_shown(best, best) == 1 and box::match_shown(1, best) == 1 and box::match_shown(best + 1, best) < 1 and box::match_shown(box::good_match, best) > 0.4);
	CHECK(box::scan_uniform(5).d0.w == 0 and box::scan_uniform(5, 0).d0.w == 1 and box::scan_uniform(5, 1, 0.5).d0 == glm::vec4(0.5, 0, 0, 2));

	printf("%d inside points, %d outside rays, %d of 2000 boxes out of view, %d failures\n", hits, misses, out_of_view, failures);
	return failures != 0 or hits < 1000 or misses < 1000 or out_of_view < 200;
}
