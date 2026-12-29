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

#include "room_guard.h"

#include "utils/json_string.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <ctime>
#include <iomanip>
#include <ostream>
#include <simdjson.h>
#include <sstream>
#include <string_view>
#include <unordered_set>

namespace
{
using namespace room_guard;
using element = simdjson::simdjson_result<simdjson::dom::element>;

constexpr const char * shapes[] = {"wall", "box", "edge", "zone"};

constexpr std::pair<const char *, bool settings::*> switches[] = {
        {"dots", &settings::dots},
        {"boundaries", &settings::boundaries},
        {"outline", &settings::outline},
        {"suggestions", &settings::suggestions},
        {"moving_only", &settings::moving_only},
};

struct number_field
{
	const char * key;
	float settings::* member;
	float min, max;
};
constexpr number_field numbers[] = {
        {"show", &settings::show, 0.1, 3},
        {"full", &settings::full, 0, 3},
        {"above", &settings::above, 0, 3},
        {"dots_strength", &settings::dots_strength, 0, 1},
        {"boundaries_strength", &settings::boundaries_strength, 0, 1},
        {"outline_strength", &settings::outline_strength, 0, 1},
        {"outline_range", &settings::outline_range, 0.5, 20},
        {"moving_speed", &settings::moving_speed, 0.05, 3},
        {"moving_hold", &settings::moving_hold, 0, 600},
};

constexpr std::pair<const char *, float & (*)(passthrough_box &)> box_fields[] = {
        {"x", [](passthrough_box & b) -> float & { return b.origin.x; }},
        {"y", [](passthrough_box & b) -> float & { return b.origin.y; }},
        {"z", [](passthrough_box & b) -> float & { return b.origin.z; }},
        {"yaw", [](passthrough_box & b) -> float & { return b.yaw; }},
        {"width", [](passthrough_box & b) -> float & { return b.width; }},
        {"depth", [](passthrough_box & b) -> float & { return b.depth; }},
        {"above", [](passthrough_box & b) -> float & { return b.above; }},
        {"below", [](passthrough_box & b) -> float & { return b.below; }},
};

std::string text(element e, std::string fallback)
{
	std::string_view s;
	return e.get(s) ? fallback : std::string(s);
}

float number(element e, float fallback)
{
	double d; // also accepts whole numbers
	return e.get(d) ? fallback : float(d);
}

boundary::shape shape(element e)
{
	const std::string s = text(e, "box");
	for (int i = 0; i < int(std::size(shapes)); ++i)
		if (s == shapes[i])
			return boundary::shape(i);
	return boundary::shape::box;
}

// Finite numbers, and not larger than a house
bool sane(passthrough_box b)
{
	return b.valid() and std::ranges::all_of(box_fields, [&](const auto & f) { const float v = f.second(b); return std::isfinite(v) and std::abs(v) <= 100; });
}
} // namespace

namespace room_guard
{
float distance(const passthrough_box & b, glm::vec3 p)
{
	const auto v = b.get_volume();
	const glm::vec3 q = glm::abs(v.to_box * (p - v.center)) - v.half;
	return std::hypot(std::max(q.x, 0.f), std::max(q.z, 0.f));
}

float distance(const passthrough_box & b, const body & who, float above)
{
	float res = INFINITY;
	if (who.parts[0] and b.origin.y + b.above < who.parts[0]->y - storey)
		return res;
	for (const auto & p: who.parts)
		if (p and b.origin.y - b.below <= p->y + above)
			res = std::min(res, distance(b, *p));
	return res;
}

std::string set::free_name(const std::string & wanted, const boundary * except) const
{
	std::unordered_set<std::string_view> taken;
	for (const auto & b: boundaries)
		if (&b != except and b.name.starts_with(wanted))
			taken.insert(b.name);
	for (int n = 1;; ++n)
		if (std::string name = n == 1 ? wanted : wanted + " " + std::to_string(n); not taken.contains(name))
			return name;
}

void set::put(boundary & b, const passthrough_box & box, const box_set & room)
{
	b.box = box;
	room.place.inverse().move(b.box);
}

boundary * set::add(const std::string & name, boundary::shape kind, const passthrough_box & box, const box_set & room)
{
	if (not room.place_valid or room.room.empty() or boundaries.size() >= max_boundaries or not box.valid())
		return nullptr;
	boundary b{.name = free_name(name), .room = room.room, .kind = kind};
	if (kind == boundary::shape::zone)
	{
		// Never one that was used before: the PC may still have the screens of a zone that was removed
		b.id = std::time(nullptr);
		for (const auto & other: boundaries)
			b.id = std::max(b.id, other.id + 1);
	}
	put(b, box, room);
	boundaries.push_back(b);
	selected = boundaries.size() - 1;
	return &boundaries.back();
}

void set::remove_current()
{
	if (selected < boundaries.size())
		boundaries.erase(boundaries.begin() + selected);
	selected = selected ? selected - 1 : 0;
}

// 5 cm between showing and hiding, so that it doesn't flicker at the limit
static bool is_near(bool before, float distance, float show)
{
	return distance < show + (before ? 0.05f : 0.f) or std::isinf(show);
}

void update_boxes(std::vector<named_box> & boxes, const body & who, const settings & options, float seconds, bool everything)
{
	for (auto & b: boxes)
	{
		b.near = is_near(b.near, distance(b.box, who, options.above), b.from.distance(options.show));
		const float want = everything or b.near;
		const float step = seconds * (want > b.light ? 6 : 3);
		b.light += std::clamp(want - b.light, -step, step);
	}
}

void motion::update(double now, std::optional<glm::vec3> head, float speed)
{
	// After a gap, the way in between is not known
	if (not path.empty() and (now < path.back().first or now - path.back().first > window))
		path.clear();
	if (not head)
		return;
	path.emplace_back(now, *head);
	while (path.size() > 2 and now - path[1].first >= window)
		path.pop_front();
	if (not rest)
		rest = head;
	const double passed = now - path.front().first;
	const bool fast = passed >= window * 0.8 and glm::distance(path.front().second, *head) > speed * passed;
	if (fast or glm::distance(*rest, *head) > creep)
	{
		rest = head;
		until_from = now;
	}
}

void set::update(const body & who, const box_set & room, float seconds, bool everything)
{
	const float target = everything or moving or not options.moving_only ? 1 : 0;
	awake += std::clamp(target - awake, -seconds, seconds * 8);
	for (auto & b: boundaries)
	{
		if (not here(b, room))
		{
			b.near = false;
			b.light = 0;
			continue;
		}
		const float d = distance(b.box, who, options.above);
		const float show = b.from.distance(options.show);
		b.near = is_near(b.near, d, show);
		float want = 0;
		if (everything)
			want = 1;
		else if (b.kind == boundary::shape::zone)
			want = 0;
		else if (b.near and b.enabled and options.boundaries)
		// Visible from the start: a warning that begins at nothing is noticed too late
		{
			// An own distance also moves the one of full strength
			const float full = options.full * show / options.show;
			want = std::isinf(show) ? 1 : std::clamp(1 - (d - full) / std::max(show - full, 0.01f), 0.25f, 1.f);
		}
		if (target == 0)
			want = 0;
		// Quick to appear, slower to go
		const float step = seconds * (want > b.light ? 8 : 3);
		b.light += std::clamp(want - b.light, -step, step);
	}
}

void set::room_saved(const std::string & name, const box_set & room)
{
	if (name == room.room)
		return;
	for (auto & b: boundaries)
		if (here(b, room))
		{
			// From now on, room coordinates are those of the headset today
			room.place.move(b.box);
			b.room = name;
		}
}

std::string set::shared_zones(const box_set & room) const
{
	if (not room.place_valid or room.room.empty())
		return {};
	std::ostringstream json;
	json << std::fixed << std::setprecision(3) << "{\"room\":" << json_string(room.room) << ",\"zones\":[";
	for (const char * comma = ""; const auto & b: boundaries)
	{
		passthrough_box box = b.box;
		if (b.kind != boundary::shape::zone or not here(b, room) or not sane(box))
			continue;
		// A line of the Android log holds 4000 characters
		if (json.tellp() > 2700)
			break;
		json << comma << "{\"id\":" << b.id << ",\"name\":" << json_string(b.name.size() > 60 ? "Screens" : b.name) << ",\"enabled\":" << (b.enabled ? "true" : "false");
		comma = ",";
		for (const auto & [key, member]: box_fields)
			json << ",\"" << key << "\":" << member(box);
		json << "}";
	}
	json << "]}";
	return json.str();
}

// inf and nan are not valid json, see box_set::save
void set::save(std::ostream & json) const
{
	json << ",\"room_guard\":{";
	const char * comma = "";
	for (const auto & [key, member]: switches)
	{
		json << comma << "\"" << key << "\":" << (options.*member ? "true" : "false");
		comma = ",";
	}
	for (const auto & f: numbers)
		if (std::isfinite(options.*f.member))
			json << ",\"" << f.key << "\":" << options.*f.member;
	json << "},\"room_boundaries_version\":2,\"room_boundaries\":[";
	comma = "";
	for (const auto & b: boundaries)
	{
		passthrough_box box = b.box;
		if (not sane(box))
			continue;
		json << comma << "{\"name\":" << json_string(b.name) << ",\"room\":" << json_string(b.room) << ",\"kind\":\"" << shapes[int(b.kind)] << "\",\"enabled\":" << (b.enabled ? "true" : "false");
		if (b.id)
			json << ",\"id\":" << b.id;
		comma = ",";
		for (const auto & [key, member]: box_fields)
			json << ",\"" << key << "\":" << member(box);
		b.from.save(json);
		json << "}";
	}
	json << "]";
}

void set::load(const simdjson::dom::element & root)
{
	if (simdjson::dom::element o; not root["room_guard"].get(o))
	{
		for (const auto & [key, member]: switches)
			if (bool v; not o[key].get(v))
				options.*member = v;
		for (const auto & f: numbers)
			options.*f.member = std::clamp(number(o[f.key], options.*f.member), f.min, f.max);
	}
	simdjson::dom::array list;
	if (root["room_boundaries"].get(list))
		return;
	boundaries.clear();
	const bool first_version = number(root["room_boundaries_version"], 1) < 2;
	for (simdjson::dom::element e: list)
	{
		boundary b{.name = text(e["name"], "Boundary"), .room = text(e["room"], ""), .kind = shape(e["kind"]), .box = {.front = 0, .sides = 0}};
		if (bool v; not e["enabled"].get(v))
			b.enabled = v;
		if (int64_t v; not e["id"].get(v))
			b.id = v;
		for (const auto & [key, member]: box_fields)
			member(b.box) = number(e[key], member(b.box));
		b.from.load(e);
		// The first version put walls on the recorded floor, also when they were marked on the floor above.
		// They were touched higher than they reach: put them where somebody stood who touched them at 1.1 m
		if (first_version and b.kind == boundary::shape::wall and b.box.above < -0.3f)
		{
			const float height = b.box.above + b.box.below;
			b.box.below = 1.1f;
			b.box.above = height - b.box.below;
		}
		if (sane(b.box) and boundaries.size() < max_boundaries)
			boundaries.push_back(b);
	}
}

void trust::update(double now, uint32_t stage_changes, std::optional<glm::vec3> head)
{
	if (changes and *changes != stage_changes)
		doubt();
	changes = stage_changes;
	if (head)
	{
		// Also after a pause, when the headset was taken off. It may be put on again nearby, but not at the other end of the house
		if (last and glm::distance(*head, last->second) > jump + std::min(speed * (now - last->first), 1.5))
			doubt();
		if (lost_since and now - *lost_since > lost_time)
			doubt();
		lost_since.reset();
		last = {now, *head};
	}
	// Frames stop while the headset is not worn: that alone is not a loss of tracking
	else if (not lost_since or now - last_call > 1)
		lost_since = now;
	last_call = now;
}

std::optional<plan> plan::parse(std::span<const char> data)
{
	const auto end = std::ranges::find(data, '\n');
	if (end == data.end() or end - data.begin() > 100'000)
		return std::nullopt;
	simdjson::dom::parser parser;
	simdjson::dom::element head;
	if (parser.parse(data.data(), end - data.begin()).get(head))
		return std::nullopt;
	const auto count = [&](const char * key) { return size_t(std::max(number(head[key], -1), -1.f)); };
	const size_t dots = count("dots"), lines = count("lines");
	if (number(head["version"], 0) != 1 or dots > max_dots or lines > max_lines)
		return std::nullopt;
	const auto body = data.subspan(end - data.begin() + 1);
	if (body.size() != (dots * 3 + lines * 6) * sizeof(int16_t))
		return std::nullopt;
	std::vector<int16_t> v(body.size() / sizeof(int16_t));
	if (not v.empty())
		std::memcpy(v.data(), body.data(), body.size());
	const auto at = [&](size_t i) { return glm::vec3(v[i], v[i + 1], v[i + 2]) / 1000.f; };

	plan res{.room = text(head["room"], ""), .floor = number(head["floor"], 0)};
	if (res.room.empty() or not std::isfinite(res.floor))
		return std::nullopt;
	for (size_t i = 0; i < dots; ++i)
		res.dots.push_back(at(3 * i));
	for (size_t i = 0; i < lines; ++i)
		res.lines.push_back({at(3 * dots + 6 * i), at(3 * dots + 6 * i + 3)});
	simdjson::dom::array list;
	if (not head["suggestions"].get(list))
		for (simdjson::dom::element e: list)
		{
			boundary b{.name = text(e["name"], "Boundary"), .room = res.room, .kind = shape(e["kind"]), .box = {.front = 0, .sides = 0}};
			b.box.origin = {number(e["x"], NAN), number(e["y"], res.floor), number(e["z"], NAN)};
			b.box.yaw = number(e["yaw"], 0);
			b.box.width = number(e["width"], 0);
			b.box.depth = number(e["depth"], 0);
			b.box.above = std::clamp(number(e["height"], 1), 0.05f, 5.f);
			b.box.below = 0;
			if (sane(b.box) and res.suggestions.size() < max_suggestions)
				res.suggestions.push_back(b);
		}
	return res;
}

void plan::drop_known(const std::vector<boundary> & boundaries)
{
	std::erase_if(suggestions, [&](const boundary & s) {
		const auto a = s.box.get_volume();
		return std::ranges::any_of(boundaries, [&](const boundary & b) {
			const auto c = b.box.get_volume();
			return b.kind != boundary::shape::zone and b.room == room and std::hypot(a.center.x - c.center.x, a.center.z - c.center.z) < 0.25f and
			       std::abs(a.half.x * a.half.z - c.half.x * c.half.z) < 0.5f * std::max(a.half.x * a.half.z, c.half.x * c.half.z) + 0.02f;
		});
	});
}

void draw(std::vector<mark> & out, const passthrough_box & b, uint32_t colour, bool pieces)
{
	const auto v = b.get_volume();
	const glm::mat3 to_room = glm::transpose(v.to_box);
	const auto line = [&](glm::vec3 p, glm::vec3 q, float width) {
		p = v.center + to_room * p;
		q = v.center + to_room * q;
		const int n = pieces ? std::max(1, int(std::ceil(glm::distance(p, q) / 0.3f))) : 1;
		for (int i = 0; i < n; ++i)
			out.push_back({glm::mix(p, q, float(i) / n), width, glm::mix(p, q, float(i + 1) / n), colour});
	};
	const glm::vec3 h = v.half;
	constexpr float edge = 0.012, thin = 0.004;
	for (float s: {-1.f, 1.f})
		for (float t: {-1.f, 1.f})
		{
			line({-h.x, s * h.y, t * h.z}, {h.x, s * h.y, t * h.z}, edge);
			line({s * h.x, -h.y, t * h.z}, {s * h.x, h.y, t * h.z}, edge);
			line({s * h.x, t * h.y, -h.z}, {s * h.x, t * h.y, h.z}, edge);
		}
	// Grid. Thin things get one, in the middle of their thickness
	const auto grid = [&](int along, int across, float at) {
		const int columns = std::ceil(2 * h[along] / 0.25f), rows = std::ceil(2 * h.y / 0.25f);
		glm::vec3 p, q;
		p[across] = q[across] = at;
		for (int i = 1; i < columns; ++i)
		{
			p[along] = q[along] = h[along] * (2.f * i / columns - 1);
			p.y = -h.y;
			q.y = h.y;
			line(p, q, thin);
		}
		for (int i = 1; i < rows; ++i)
		{
			p.y = q.y = h.y * (2.f * i / rows - 1);
			p[along] = -h[along];
			q[along] = h[along];
			line(p, q, thin);
		}
	};
	for (int along: {0, 2})
	{
		const int across = 2 - along;
		if (h[along] < 0.1f)
			continue;
		if (h[across] < 0.1f)
			grid(along, across, 0);
		else
		{
			grid(along, across, -h[across]);
			grid(along, across, h[across]);
		}
	}
}

dot_grid::dot_grid(std::vector<glm::vec3> dots)
{
	if (dots.empty())
		return;
	const auto place = [](glm::vec3 p) { return glm::ivec2(std::floor(p.x / cell), std::floor(p.z / cell)); };
	glm::ivec2 to = from = place(dots[0]);
	for (const auto & p: dots)
	{
		from = glm::min(from, place(p));
		to = glm::max(to, place(p));
	}
	size = to - from + 1;
	const auto index = [&](glm::vec3 p) { const auto c = place(p) - from; return size_t(c.y) * size.x + c.x; };
	std::ranges::stable_sort(dots, {}, index);
	start.assign(size_t(size.x) * size.y + 1, 0);
	for (const auto & p: dots)
		++start[index(p) + 1];
	for (size_t i = 1; i < start.size(); ++i)
		start[i] += start[i - 1];
	sorted = std::move(dots);
}

std::vector<std::pair<uint32_t, uint32_t>> dot_grid::near(const body & who, float range) const
{
	std::vector<std::pair<uint32_t, uint32_t>> res;
	uint32_t total = 0;
	for (int y = 0; y < size.y; ++y)
		for (int x = 0; x < size.x; ++x)
		{
			const size_t i = size_t(y) * size.x + x;
			const uint32_t n = start[i + 1] - start[i];
			if (n == 0)
				continue;
			const glm::vec2 lo = glm::vec2(from + glm::ivec2(x, y)) * cell;
			const bool reach = std::ranges::any_of(who.parts, [&](const auto & p) {
				if (not p)
					return false;
				const glm::vec2 q{p->x, p->z};
				return glm::distance(q, glm::clamp(q, lo, lo + cell)) < range;
			});
			if (not reach or total + n > max_drawn)
				continue;
			total += n;
			if (not res.empty() and res.back().first + res.back().second == start[i])
				res.back().second += n;
			else
				res.push_back({start[i], n});
		}
	return res;
}
} // namespace room_guard
