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

#include "box_set.h"

#include "utils/json_string.h"

#include <cstdio>
#include <iomanip>
#include <ostream>
#include <simdjson.h>
#include <sstream>

namespace
{
constexpr std::pair<const char *, float & (*)(passthrough_box &)> numbers[] = {
        {"x", [](passthrough_box & b) -> float & { return b.origin.x; }},
        {"y", [](passthrough_box & b) -> float & { return b.origin.y; }},
        {"z", [](passthrough_box & b) -> float & { return b.origin.z; }},
        {"yaw", [](passthrough_box & b) -> float & { return b.yaw; }},
        {"width", [](passthrough_box & b) -> float & { return b.width; }},
        {"depth", [](passthrough_box & b) -> float & { return b.depth; }},
        {"above", [](passthrough_box & b) -> float & { return b.above; }},
        {"below", [](passthrough_box & b) -> float & { return b.below; }},
        {"front", [](passthrough_box & b) -> float & { return b.front; }},
        {"sides", [](passthrough_box & b) -> float & { return b.sides; }},
};

constexpr std::pair<const char *, bool named_box::*> flags[] = {
        {"enabled", &named_box::enabled},
        {"one_sided", &named_box::one_sided},
        {"piano", &named_box::piano},
        {"anchored", &named_box::anchored},
};

using element = simdjson::simdjson_result<simdjson::dom::element>;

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

bool finite(passthrough_box b)
{
	return std::ranges::all_of(numbers, [&](const auto & n) { return std::isfinite(n.second(b)); });
}
} // namespace

constexpr const char * kinds[] = {"standard", "own", "always"};

void shown_from::save(std::ostream & json) const
{
	json << ",\"shown_from\":\"" << kinds[int(how)] << "\"";
	if (std::isfinite(own))
		json << ",\"distance\":" << own;
}

void shown_from::load(const simdjson::dom::element & e)
{
	const std::string s = text(e["shown_from"], "");
	for (int i = 0; i < 3; ++i)
		if (s == kinds[i])
			how = kind(i);
	own = std::clamp(number(e["distance"], own), min, max);
}

// inf and nan are not valid json: a box with those is not written, or the whole settings file could not be read again
void box_set::save(std::ostream & json) const
{
	json << ",\"box_layouts\":[";
	for (const char * l_comma = ""; const auto & l: layouts)
	{
		json << l_comma << "{\"name\":" << json_string(l.name) << ",\"boxes\":[";
		l_comma = ",";
		for (const char * b_comma = ""; const auto & b: l.boxes)
		{
			passthrough_box box = b.box;
			if (not finite(box))
				continue;
			json << b_comma << "{\"name\":" << json_string(b.name);
			b_comma = ",";
			for (const auto & [key, member]: flags)
				json << ",\"" << key << "\":" << (b.*member ? "true" : "false");
			for (const auto & [key, member]: numbers)
				json << ",\"" << key << "\":" << member(box);
			b.from.save(json);
			json << "}";
		}
		json << "]}";
	}
	json << "],\"box_layout\":" << active;
	if (not room.empty() and std::isfinite(place.yaw + place.shift.x + place.shift.y + place.shift.z))
		json << ",\"box_room\":{\"name\":" << json_string(room) << ",\"yaw\":" << place.yaw << ",\"x\":" << place.shift.x << ",\"y\":" << place.shift.y << ",\"z\":" << place.shift.z << "}";
}

void box_set::load(const simdjson::dom::element & root)
{
	simdjson::dom::array list;
	if (root["box_layouts"].get(list))
		return;
	layouts.clear();
	for (simdjson::dom::element l: list)
	{
		if (layouts.size() == max_layouts)
			break;
		auto & out = layouts.emplace_back(box_layout{.name = text(l["name"], "Layout")});
		simdjson::dom::array boxes;
		if (l["boxes"].get(boxes))
			continue;
		for (simdjson::dom::element e: boxes)
		{
			named_box b{.name = text(e["name"], "Box")};
			for (const auto & [key, member]: flags)
				if (bool v; not e[key].get(v))
					b.*member = v;
			for (const auto & [key, member]: numbers)
				member(b.box) = number(e[key], member(b.box));
			b.from.load(e);
			if (b.box.valid() and finite(b.box) and out.boxes.size() < max_boxes)
				out.boxes.push_back(b);
		}
	}
	active = std::max(0.f, number(root["box_layout"], 0));
	layout();
	if (simdjson::dom::element r; not root["box_room"].get(r))
	{
		room = text(r["name"], "");
		place = {.yaw = number(r["yaw"], 0), .shift = {number(r["x"], 0), number(r["y"], 0), number(r["z"], 0)}};
	}
}

std::string box_set::shared() const
{
	if (not place_valid or active >= layouts.size())
		return {};
	std::ostringstream json;
	json << std::fixed << std::setprecision(3) << "{\"room\":" << json_string(room) << ",\"boxes\":[";
	const level_pose to_room = place.inverse();
	for (const char * comma = ""; const auto & b: layouts[active].boxes)
	{
		passthrough_box box = b.box;
		if (not b.anchored or not finite(box) or not box.valid())
			continue;
		to_room.move(box);
		// A line of the Android log holds 4000 characters: the rest is not shared
		if (json.tellp() > 2700)
			break;
		json << comma << "{\"name\":" << json_string(b.name.size() > 60 ? "Box" : b.name);
		comma = ",";
		for (const auto & [key, member]: flags)
			if (member != &named_box::anchored)
				json << ",\"" << key << "\":" << (b.*member ? "true" : "false");
		for (const auto & [key, member]: numbers)
			json << ",\"" << key << "\":" << member(box);
		json << "}";
	}
	json << "]}";
	return json.str();
}

std::optional<named_box> box_set::parse_shared(const std::string & text, int64_t wanted)
{
	long long id = 0;
	int name = 0;
	named_box b{.anchored = true, .box = {.below = 0.02, .front = 0.02, .sides = 0}};
	auto & x = b.box;
	if (sscanf(text.c_str(), "%lld %f %f %f %f %f %f %f %n", &id, &x.origin.x, &x.origin.y, &x.origin.z, &x.yaw, &x.width, &x.depth, &x.above, &name) != 8 or id != wanted or name == 0)
		return std::nullopt;
	b.name = text.substr(name);
	if (b.name.empty() or not finite(x) or not x.valid() or glm::length(x.origin) > 100 or std::max({x.width, x.depth, x.above}) > 10 or x.above < 0)
		return std::nullopt;
	return b;
}

bool box_set::add_shared(named_box b)
{
	if (not place_valid or boxes().size() >= max_boxes or std::ranges::any_of(boxes(), [&](const auto & o) { return o.name == b.name; }))
		return false;
	place.move(b.box);
	b.anchored = true;
	b.fresh = true;
	b.piano = false;
	boxes().push_back(b);
	return true;
}

void box_set::load_single(const passthrough_box & box)
{
	if (layouts.empty() and box.valid())
		layout().boxes.push_back({.name = "Piano", .piano = true, .box = box});
}
