// Checks when client/auto_find.h starts a search or suggests one
// g++ -std=c++20 -Iclient tools/auto_find_test.cpp -o auto_find_test && ./auto_find_test
#include "auto_find.h"
#include <cstdio>

static int failures = 0;
#define CHECK(x) do { if (!(x)) { ++failures; printf("line %d: %s\n", __LINE__, #x); } } while (0)

using action = auto_find::action;
struct result
{
	int finds = 0, suggestions = 0;
	double first_find = -1;
};

struct world
{
	auto_find a;
	auto_find::input in{.enabled = true, .idle = true, .pc = auto_find::pc_state{.room = "r"}, .pid = 7, .head = glm::vec3{0, 1.6, 0}};
	double t = 100;
	result run(double seconds)
	{
		result r;
		for (double end = t + seconds; t < end; t += 1. / 72)
		{
			in.now = t;
			switch (a.update(in))
			{
				case action::find:
					++r.finds;
					if (r.first_find < 0)
						r.first_find = t;
					break;
				case action::suggest:
					++r.suggestions;
					break;
				case action::none:
					break;
			}
		}
		return r;
	}
};

int main()
{
	{ // once at startup, after a short wait, and never again
		world w;
		auto r = w.run(300);
		CHECK(r.finds == 1 and r.suggestions == 0 and r.first_find > 102.9 and r.first_find < 103.2);
		w.a.restart(); // the stream reconnects
		r = w.run(300);
		CHECK(r.finds == 0 and r.suggestions == 0);
	}
	{ // switched off, no PC, no saved room, or already found: nothing
		for (int k = 0; k < 4; ++k)
		{
			world w;
			if (k == 0)
				w.in.enabled = false;
			if (k == 1)
				w.in.pc.reset();
			if (k == 2)
				w.in.pc->room.clear();
			if (k == 3)
				w.in.pc->found_by = 7;
			auto r = w.run(50);
			++w.in.stage_changes;
			if (k == 3)
				w.in.stage_changes = 0;
			auto q = w.run(50);
			CHECK(r.finds + r.suggestions + q.finds + q.suggestions == 0);
		}
	}
	{ // the PC program shows up in the middle of a game: don't interrupt
		world w;
		w.in.pc.reset();
		w.run(120);
		w.in.pc = auto_find::pc_state{.room = "r"};
		auto r = w.run(100);
		CHECK(r.finds == 0 and r.suggestions == 0);
	}
	{ // in a menu at first: wait
		world w;
		w.in.idle = false;
		CHECK(w.run(20).finds == 0);
		w.in.idle = true;
		CHECK(w.run(20).finds == 1);
	}
	{ // coordinates changed by the headset: one suggestion, not a search
		world w;
		w.run(20);
		++w.in.stage_changes;
		auto r = w.run(200);
		CHECK(r.finds == 0 and r.suggestions == 1);
		w.in.stage_changes += 3;
		CHECK(w.run(30).suggestions == 1);
		++w.in.stage_changes;
		CHECK(w.run(20).suggestions == 0); // too soon after the last one
		CHECK(w.run(60).suggestions == 1); // but not forgotten
		++w.in.stage_changes;
		w.a.found();
		w.run(1);
		w.a.found();
		CHECK(w.run(200).suggestions == 0);
	}
	{ // a change in the lobby, between two streams
		world w;
		w.run(20);
		++w.in.stage_changes;
		w.t += 500;
		w.a.restart();
		CHECK(w.run(20).suggestions == 1);
	}
	{ // jump of the head position; fast walking is fine
		world w;
		w.run(20);
		result r;
		for (int i = 0; i < 700; ++i)
		{
			w.in.head->x += 5.f / 72;
			r.suggestions += w.run(1. / 72).suggestions;
		}
		CHECK(r.suggestions == 0);
		w.in.head->z += 2;
		CHECK(w.run(20).suggestions == 1);
	}
	for (const double pause: {0.05, 0.2, 0.5})
		for (const bool jumped: {false, true})
		{ // skipped frames: walking on is fine, a jump is not
			world w;
			w.run(20);
			w.t += pause;
			w.in.head->x += 2.5 * pause + (jumped ? 0.8 : 0);
			CHECK(w.run(20).suggestions == jumped);
		}
	{ // tracking lost shortly, then for long
		world w;
		w.run(20);
		auto h = w.in.head;
		w.in.head.reset();
		w.run(1);
		w.in.head = h;
		CHECK(w.run(20).suggestions == 0);
		w.in.head.reset();
		CHECK(w.run(10).suggestions == 0);
		w.in.head = h;
		CHECK(w.run(20).suggestions == 1);
	}
	{ // headset taken off for an hour, put back in another place without a change of coordinates
		world w;
		w.run(20);
		w.t += 3600;
		w.in.head = glm::vec3{4, 1.6, 0};
		CHECK(w.run(20).suggestions == 0);
	}
	{ // message of the PC
		auto p = auto_find::pc_state::parse("1000 20261225-064619 4321", 1010);
		CHECK(p and p->room == "20261225-064619" and p->found_by == 4321);
		p = auto_find::pc_state::parse("1000 - -", 1010);
		CHECK(p and p->room.empty() and p->found_by == 0);
		CHECK(not auto_find::pc_state::parse("1000 r 1", 1020));
		CHECK(not auto_find::pc_state::parse("", 1020));
		CHECK(not auto_find::pc_state::parse("1000 r", 1000));
	}
	printf("%d failures\n", failures);
	return failures != 0;
}
