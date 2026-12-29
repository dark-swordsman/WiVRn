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

// The page "Room": everything the user marked in one list and on a map, whether it shows the real room or warns of it.
// Also the window of the room editor. See room_objects.h, room_guard.h and box_set.h

#include "application.h"
#include "configuration.h"
#include "gui_common.h"
#include "gui_setting_list.h"
#include "gui_settings.h"
#include "render/imgui_impl.h"
#include "render/ui_theme.h"
#include "render/ui_widgets.h"
#include "room_edit.h"
#include "room_objects.h"
#include "utils/i18n.h"

#include <IconsFontAwesome7.h>
#include <algorithm>
#include <cmath>
#include <imgui.h>
#include <spdlog/fmt/fmt.h>

namespace ui = wivrn::ui;
using room_objects::object;
using room_objects::ref;
using room_objects::type;

namespace wivrn::gui
{
namespace
{
const char * icon(type t)
{
	switch (t)
	{
		case type::wall:
			return ICON_FA_TABLE_CELLS_LARGE;
		case type::box:
			return ICON_FA_CUBE;
		case type::edge:
			return ICON_FA_MINUS;
		case type::zone:
			return ICON_FA_DISPLAY;
		default:
			return ICON_FA_EYE;
	}
}
std::string type_name(type t)
{
	switch (t)
	{
		case type::wall:
			return _("Wall");
		case type::box:
			return _("Box");
		case type::edge:
			return _("Edge");
		case type::zone:
			return _("Screen zone");
		default:
			return _("Cutout");
	}
}
// The same colours as in the room
ImVec4 colour(type t)
{
	return t == type::cutout ? ImVec4{0.25, 0.65, 1, 1} : t == type::zone ? ImVec4{0.75, 0.4, 1, 1}
	                                                                      : ImVec4{1, 0.5, 0.1, 1};
}
constexpr ImVec4 chosen_colour{0.1, 0.9, 0.3, 1};

// On another floor than the user
bool elsewhere(const object & o, const std::optional<level_pose> & user)
{
	if (not user)
		return false;
	const auto [bottom, top] = room_edit::heights(o.box);
	return top < user->shift.y - room_guard::storey or bottom > user->shift.y + 0.3f;
}

struct page_state
{
	int filter = 0; // 0: all, then the types
	int zoom = 0;
	size_t first = 0; // page of the list
	size_t count = 0;
	int last_frame = -10;
	float yaw = 0; // up on the map is where the user looked when the page was opened
	std::vector<ref> order;
};
page_state state;
constexpr size_t rows = 6;

void show_in_list(ref r)
{
	if (const auto it = std::ranges::find(state.order, r); it != state.order.end())
		state.first = (it - state.order.begin()) / rows * rows;
}

// Seen from above. Returns what was pressed
std::optional<ref> map(const std::vector<object> & things, const std::optional<object> & chosen, const guard_context & room, const level_pose & place)
{
	const auto & t = ui::current();
	const ImVec2 size{ImGui::GetContentRegionAvail().x, 400}, p0 = ImGui::GetCursorScreenPos(), p1{p0.x + size.x, p0.y + size.y};
	const bool pressed = ImGui::InvisibleButton("##room_map", size);
	const bool hovered = ImGui::IsItemHovered();
	auto * draw = ImGui::GetWindowDrawList();
	draw->AddRectFilled(p0, p1, t.col(t.control), t.rounding);
	const ImVec2 middle{(p0.x + p1.x) / 2, (p0.y + p1.y) / 2};
	const auto note = [&](const std::string & text) {
		const ImVec2 s = ImGui::CalcTextSize(text.c_str());
		draw->AddText({middle.x - s.x / 2, middle.y - s.y / 2}, t.col(t.text_muted), text.c_str());
	};
	if (not room.user)
	{
		note(_("The headset does not know where it is."));
		return std::nullopt;
	}

	const glm::vec2 right{std::cos(state.yaw), -std::sin(state.yaw)}, ahead{-std::sin(state.yaw), -std::cos(state.yaw)};
	const auto turned = [&](glm::vec3 p) { return glm::vec2{glm::dot(glm::vec2{p.x, p.z}, right), glm::dot(glm::vec2{p.x, p.z}, ahead)}; };
	const auto corners = [](const object & o) {
		const auto v = o.box.get_volume();
		const glm::mat3 m = glm::transpose(v.to_box);
		std::array<glm::vec3, 4> res;
		for (int i = 0; i < 4; ++i)
			res[i] = v.center + m * glm::vec3{(i == 0 or i == 3 ? -1 : 1) * v.half.x, 0, (i < 2 ? -1 : 1) * v.half.z};
		return res;
	};

	// Around the user, or everything
	glm::vec2 centre = turned(room.user->shift);
	float metres = state.zoom == 0 ? 2.5f : 5;
	if (state.zoom == 2)
	{
		glm::vec2 low = centre, high = centre;
		for (const auto & o: things)
			if (o.here)
				for (const auto & c: corners(o))
				{
					low = glm::min(low, turned(c));
					high = glm::max(high, turned(c));
				}
		centre = (low + high) / 2.f;
		metres = std::max({1.5f, (high.y - low.y) / 2, (high.x - low.x) / 2 * size.y / size.x}) * 1.1f;
	}
	const float scale = size.y / 2 / metres;
	const auto at = [&](glm::vec3 p) {
		const glm::vec2 q = (turned(p) - centre) * scale;
		return ImVec2{middle.x + q.x, middle.y - q.y};
	};

	draw->PushClipRect(p0, p1, true);
	if (room.plan and room.plan->room.size())
	{
		size_t n = 0;
		const float range = metres * (1 + size.x / size.y);
		for (const auto & l: room.plan->lines)
			if (const auto a = place(l[0]); state.zoom == 2 or glm::distance(turned(a), centre) < range)
			{
				draw->AddLine(at(a), at(place(l[1])), t.col(t.border), 2);
				if (++n > 1500)
					break;
			}
	}

	// What is on this floor comes last, over the rest
	const object * under = nullptr;
	const glm::vec2 mouse = centre + glm::vec2{ImGui::GetIO().MousePos.x - middle.x, middle.y - ImGui::GetIO().MousePos.y} / scale;
	const glm::vec2 pointed = right * mouse.x + ahead * mouse.y;
	float best = 22 / scale;
	if (hovered)
		for (const auto & o: things)
			if (o.here and not elsewhere(o, room.user))
				if (const float d = room_guard::distance(o.box, {pointed.x, 0, pointed.y}) + 0.02f * std::min(o.box.width, o.box.depth); d < best)
				{
					best = d;
					under = &o;
				}
	for (const bool other: {true, false})
		for (const auto & o: things)
		{
			if (not o.here or elsewhere(o, room.user) != other)
				continue;
			const bool on = chosen and chosen->where == o.where;
			ImVec4 c = on ? chosen_colour : colour(o.what);
			c.w = on ? 1 : other or not *o.enabled ? 0.25 : 0.85;
			const auto q = corners(o);
			const ImVec2 a = at(q[0]), b = at(q[1]), e = at(q[2]), f = at(q[3]);
			const float line = on or &o == under ? 7 : 4;
			if (std::hypot(b.x - e.x, b.y - e.y) < 8)
				draw->AddLine({(a.x + f.x) / 2, (a.y + f.y) / 2}, {(b.x + e.x) / 2, (b.y + e.y) / 2}, t.col(c), o.what == type::edge ? line * 0.6f : line);
			else
			{
				draw->AddQuad(a, b, e, f, t.col(c), line * 0.7f);
				c.w *= 0.3;
				draw->AddQuadFilled(a, b, e, f, t.col(c));
			}
		}

	// The user
	const glm::vec3 forward = glm::angleAxis(room.user->yaw, glm::vec3{0, 1, 0}) * glm::vec3{0, 0, -1}, side{-forward.z, 0, forward.x};
	const float s = 14 / scale;
	draw->AddTriangleFilled(at(room.user->shift + forward * s * 1.6f), at(room.user->shift - forward * s + side * s), at(room.user->shift - forward * s - side * s), t.col(t.text));
	if (under)
	{
		const std::string & name = *under->name;
		const ImVec2 n = ImGui::CalcTextSize(name.c_str()), m = ImGui::GetIO().MousePos;
		const float x = std::clamp(m.x - n.x / 2, p0.x + 12, std::max(p1.x - n.x - 12, p0.x + 12)), y = m.y - n.y - 30 < p0.y ? m.y + 30 : m.y - n.y - 30;
		draw->AddRectFilled({x - 10, y - 6}, {x + n.x + 10, y + n.y + 6}, t.col(t.card), t.rounding);
		draw->AddText({x, y}, t.col(t.text), name.c_str());
	}
	draw->PopClipRect();
	return pressed and under ? std::optional(under->where) : std::nullopt;
}

std::string about(const object & o, const guard_context & room, float standard)
{
	if (not o.here)
		return room.place_known ? _("In another saved room") : _("Its place is not known");
	const auto [bottom, top] = room_edit::heights(o.box);
	std::string res;
	if (room.user)
		res = fmt::format(_F("{:.1f} m away, "), room_guard::distance(o.box, room.user->shift));
	if (o.what == type::edge)
		res += fmt::format(_F("{:.0f} cm high"), (o.box.origin.y - room.floor) * 100);
	else
		res += fmt::format(_F("from {:.0f} to {:.0f} cm"), (bottom - room.floor) * 100, (top - room.floor) * 100);
	if (o.what == type::zone)
		return res;
	if (o.from->how == shown_from::kind::always)
		res += _(", always shows");
	else if (o.from->how == shown_from::kind::own)
		res += fmt::format(_F(", shows at {:.0f} cm"), o.from->own * 100);
	return res;
}

// The list, nearest first. It keeps its order while the page is open
void object_list(const std::vector<object> & things, const std::optional<object> & chosen, const settings_context & ctx, const guard_context & room)
{
	auto & config = ctx.config;
	const auto & t = ui::current();
	size_t counts[5]{};
	for (const auto & o: things)
		++counts[int(o.what)];
	const std::vector<std::string> filters{
	        fmt::format(_F("All {}"), things.size()),
	        fmt::format(_F("Walls {}"), counts[int(type::wall)]),
	        fmt::format(_F("Boxes {}"), counts[int(type::box)]),
	        fmt::format(_F("Edges {}"), counts[int(type::edge)]),
	        fmt::format(_F("Cutouts {}"), counts[int(type::cutout)]),
	        fmt::format(_F("Screens {}"), counts[int(type::zone)]),
	};
	const bool changed = ui::segmented("##room_filter", filters, &state.filter, {ImGui::GetContentRegionAvail().x, 0});
	const bool opened = ImGui::GetFrameCount() - state.last_frame > 2;
	state.last_frame = ImGui::GetFrameCount();
	if (changed or opened or state.count != things.size())
	{
		state.count = things.size();
		std::vector<std::pair<float, ref>> sorted;
		for (const auto & o: things)
			if (state.filter == 0 or int(o.what) == state.filter - 1)
				sorted.push_back({not o.here ? 1e6f : (room.user ? room_guard::distance(o.box, room.user->shift) : 0) + (elsewhere(o, room.user) ? 1e3f : 0), o.where});
		std::ranges::stable_sort(sorted, {}, [](const auto & x) { return x.first; });
		state.order.clear();
		for (const auto & [distance, r]: sorted)
			state.order.push_back(r);
		state.first = 0;
		if (chosen and not opened)
			show_in_list(chosen->where);
	}
	if (state.first >= state.order.size())
		state.first = 0;

	const ImVec2 on_size{toggle_width(), ImGui::GetFrameHeight() * ui::metrics::control_height};
	for (size_t i = state.first; i < std::min(state.first + rows, state.order.size()); ++i)
	{
		const auto o = room_objects::find(config.guard, config.boxes, state.order[i]);
		if (not o)
			continue;
		const bool is_chosen = chosen and chosen->where == o->where;
		const std::string id = (o->where.cutout ? "cutout " : "boundary ") + *o->name;
		const auto row = ui::begin_list_row(("##" + id).c_str(), icon(o->what), {}, *o->name, about(*o, room, config.guard.options.show), is_chosen, on_size.x + 24);
		// What it is, at a glance: a stripe in the colour that it has in the room
		ImGui::GetWindowDrawList()->AddRectFilled({row.min.x, row.min.y + 8}, {row.min.x + 6, row.max.y - 8}, t.col(is_chosen ? chosen_colour : colour(o->what)), 3);
		if (row.clicked)
			room_objects::choose(config.guard, config.boxes, o->where);
		ImGui::SetCursorScreenPos(row.trailing(row.max.x, on_size));
		if (bool v = *o->enabled; ui::toggle(("##on " + id).c_str(), &v))
		{
			*o->enabled = v;
			config.save();
		}
		ui::end_list_row();
	}
	if (state.order.empty())
		ImGui::TextDisabled("%s", _("Nothing here yet.").c_str());
	if (state.order.size() > rows)
	{
		const size_t pages = (state.order.size() + rows - 1) / rows, page = state.first / rows;
		if (ui::button(_("Nearer"), ui::button_style::secondary) and page > 0)
			state.first -= rows;
		ImGui::SameLine();
		if (ui::button(_("Further"), ui::button_style::secondary) and page + 1 < pages)
			state.first += rows;
		ImGui::SameLine();
		ImGui::AlignTextToFramePadding();
		ImGui::TextDisabled("%s", fmt::format("{} / {}", page + 1, pages).c_str());
	}
}

// Big buttons to mark something new
void add_buttons(const settings_context & ctx, bool place_known, const std::function<void(room_guard::boundary::shape)> & mark, const std::function<void()> & mark_cutout)
{
	using shape = room_guard::boundary::shape;
	auto & config = ctx.config;
	const bool full = config.guard.boundaries.size() >= room_guard::max_boundaries, cutouts_full = config.boxes.boxes().size() >= box_set::max_boxes and std::ranges::all_of(config.boxes.boxes(), [](const named_box & b) { return b.box.valid(); });
	const std::string why = full ? fmt::format(_F("At most {} walls, boxes and edges."), room_guard::max_boundaries) : _("Use Find my room first.");
	const ImVec2 size{(ImGui::GetContentRegionAvail().x - ImGui::GetStyle().ItemSpacing.x) / 2, 0};
	const auto add = [&](type t, const std::string & label, bool enabled, const std::string & reason, const std::function<void()> & action) {
		ImGui::BeginDisabled(not enabled);
		if (ui::button(icon(t), label, ui::button_style::secondary, size))
			action();
		ImGui::EndDisabled();
		if (not enabled and ImGui::IsItemHovered(ImGuiHoveredFlags_AllowWhenDisabled))
			ctx.imgui_ctx.tooltip(reason);
	};
	add(type::wall, _("Mark walls"), place_known and not full, why, [&] { mark(shape::wall); });
	ImGui::SameLine();
	add(type::box, _("Mark a solid box"), place_known and not full, why, [&] { mark(shape::box); });
	add(type::edge, _("Mark an edge"), place_known and not full, why, [&] { mark(shape::edge); });
	ImGui::SameLine();
	add(type::cutout, _("Mark a cutout"), not cutouts_full, fmt::format(_F("At most {} cutouts in a layout."), box_set::max_boxes), mark_cutout);
	add(type::zone, _("Screen zone where I am"), place_known and not full, why, [&] { mark(shape::zone); });
}

// The screens of a zone are placed in WayVR, by hand. The PC shows them for that, wherever the user is
void screen_rows(std::vector<setting> & list, const settings_context & ctx, int64_t zone, bool here)
{
	const auto status = pc_screens_status();
	const std::string what = status ? status->first : "";
	const bool arranging = what == "arranging" and status->second == zone;
	const std::string problem = not status ? _("The screen helper on the PC is not running.") : what == "no-wayvr"              ? _("WayVR is not running.")
	                                                                                    : what == "old-wayvr"                   ? _("This WayVR cannot place screens.")
	                                                                                    : what == "no-position" or not here     ? _("Use Find my room first.")
	                                                                                    : what == "arranging" and not arranging ? _("Another zone is being arranged.")
	                                                                                                                            : "";
	list.push_back({
	        .id = "##zone_arrange",
	        .label = arranging ? _("Arranging the screens") : _("Its screens"),
	        .description = arranging ? _("Every change is saved. Switch screens on and off with the watch of WayVR.") : _("Shown by WayVR while you are in this zone. Outside, everything is as usual."),
	        .ui = ui_kind::button,
	        .button_label = arranging ? _("Finished") : _("Arrange"),
	        .on_click = [&ctx, zone, arranging] { ctx.screens(arranging ? "done" : "arrange", zone); },
	        .enabled = [ok = arranging or (problem.empty() and ctx.screens)] { return ok; },
	        .disabled_tooltip = problem,
	});
	if (not arranging)
		return;
	static double sure = -10;
	const bool again = ImGui::GetTime() - sure < 4;
	list.push_back({
	        .id = "##zone_clear",
	        .label = _("Start again"),
	        .description = _("Puts all screens in front of you."),
	        .ui = ui_kind::button,
	        .button_label = again ? _("Press again to start again") : _("Forget their places"),
	        .on_click = [&ctx, zone, again] {
		        sure = again ? -10 : ImGui::GetTime();
		        if (again)
			        ctx.screens("clear", zone); },
	});
}

// Rows for one thing, the same for all kinds as far as it makes sense.
// remember: before each change. later: what must wait until all rows are drawn, because the thing is gone or somewhere else afterwards
void object_settings(std::vector<setting> & list, const settings_context & ctx, const object & o, float floor, std::function<void(const std::string &)> remember, std::function<void()> & later, std::function<void()> became = [] {})
{
	auto & config = ctx.config;
	const auto save = [&config] { config.save(); };

	std::vector<std::string> names{*o.name};
	const auto offer = [&](auto & owner, auto * self) {
		for (const auto & name: {_("Wall"), _("Desk"), _("Table"), _("Keyboard"), _("Monitor"), _("Piano"), _("Shelf"), _("Cabinet"), _("Bed"), _("Couch"), _("Chair"), _("Door"), _("Window"), _("Stairs"), _("Step"), _("Railing"), _("Lamp"), _("Corner"), _("Drink"), _("Box"), _("Edge"), _("Screens")})
			if (auto n = owner.free_name(name, self); n != self->name)
				names.push_back(n);
	};
	if (o.where.cutout)
		offer(config.boxes, &config.boxes.boxes()[o.where.index]);
	else
		offer(config.guard, &config.guard.boundaries[o.where.index]);
	list.push_back({
	        .id = "##object_name",
	        .label = _("Name"),
	        .ui = ui_kind::combo,
	        .get_int = [] { return 0; },
	        .set_int = [name = o.name, names, remember, save](int v) { remember("name"); *name = names[v]; save(); },
	        .options = [names] { return names; },
	        .title = _("Name"),
	});
	if (o.what == type::zone)
		screen_rows(list, ctx, config.guard.boundaries[o.where.index].id, o.here);
	else
		list.push_back({
		        .id = "##object_type",
		        .label = _("Kind"),
		        .description = o.where.cutout ? _("Shows the real thing.") : _("Warns you with lines."),
		        .ui = ui_kind::segmented,
		        .get_int = [t = int(o.what)] { return t; },
		        .set_int = [&config, r = o.where, remember, save, &later, became](int v) { later = [&config, r, v, remember, save, became] {
			remember("kind");
			if (room_objects::become(config.guard, config.boxes, r, type(v)))
				save();
			became(); }; },
		        .options = [] { return std::vector<std::string>{type_name(type::wall), type_name(type::box), type_name(type::edge), type_name(type::cutout)}; },
		        .enabled = [&config, r = o.where] { return room_objects::can_become(config.guard, config.boxes, r, r.cutout ? type::box : type::cutout); },
		        .disabled_tooltip = o.where.cutout and config.boxes.boxes()[o.where.index].piano ? _("This cutout is saved together with the room: it has to stay one.") : _("Use Find my room first."),
		});
	list.push_back({
	        .id = "##object_on",
	        .label = _("In use"),
	        .ui = ui_kind::toggle,
	        .get_bool = [on = o.enabled] { return *on; },
	        .set_bool = [on = o.enabled, remember, save](bool v) { remember("enabled"); *on = v; save(); },
	});

	shown_from & from = *o.from;
	const float standard = config.guard.options.show;
	if (o.what != type::zone)
		list.push_back({
		        .id = "##shown_from",
		        .label = _("Appears"),
		        .description = _("When you or your hands come near."),
		        .ui = ui_kind::combo,
		        .get_int = [&from] { return int(from.how); },
		        .set_int = [&from, remember, save](int v) { remember("shown"); from.how = shown_from::kind(v); save(); },
		        .options = [standard] { return std::vector<std::string>{fmt::format(_F("Like the others ({:.0f} cm)"), standard * 100), _("At its own distance"), _("Always")}; },
		        .title = _("Appears"),
		});
	if (from.how == shown_from::kind::own and o.what != type::zone)
		list.push_back({
		        .id = "##shown_from_own",
		        .label = _("Its own distance"),
		        .ui = ui_kind::slider,
		        .get_int = [&from] { return int(std::lround(from.own * 100)); },
		        .set_int = [&from, remember, save](int v) { remember("shown"); from.own = std::clamp(v / 100.f, shown_from::min, shown_from::max); save(); },
		        .v_min = int(shown_from::min * 100),
		        .v_max = int(shown_from::max * 100),
		        .fmt = "%d cm",
		        .default_int = int(std::lround(standard * 100)),
		});

	if (o.here)
	{
		const auto height = [&](const char * id, std::string label, std::string description, bool top) {
			const auto now = [&config, r = o.where, floor, top] {
				const auto x = room_objects::find(config.guard, config.boxes, r);
				const auto h = x ? room_edit::heights(x->box) : std::pair{0.f, 0.f};
				return int(std::lround(((top ? h.second : h.first) - floor) * 100));
			};
			list.push_back({
			        .id = id,
			        .label = std::move(label),
			        .description = std::move(description),
			        .ui = ui_kind::slider,
			        .get_int = now,
			        .set_int = [&config, r = o.where, floor, top, remember, save](int v) {
				        remember(top ? "top" : "bottom");
				        auto x = room_objects::find(config.guard, config.boxes, r);
				        (top ? room_edit::set_top : room_edit::set_bottom)(x->box, floor + v / 100.f);
				        room_objects::put(config.guard, config.boxes, r, x->box);
				        save(); },
			        .v_min = std::min(-50, now()),
			        .v_max = std::max(350, now()),
			        .fmt = "%d cm",
			});
		};
		height("##object_top", _("Top"), _("Above the floor of the recorded room."), true);
		height("##object_bottom", _("Bottom"), "", false);
	}
	if (o.where.cutout)
	{
		auto & b = config.boxes.boxes()[o.where.index];
		list.push_back({
		        .id = "##object_one_sided",
		        .label = _("Only from the front"),
		        .description = _("Hides it while you are behind it."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&b] { return b.one_sided; },
		        .set_bool = [&b, remember, save](bool v) { remember("one_sided"); b.one_sided = v; save(); },
		});
	}
}

void nothing(const std::string &) {}
} // namespace

void settings_room(const settings_context & ctx, const guard_context & room)
{
	auto & config = ctx.config;
	auto & guard = config.guard;
	auto & boxes = config.boxes;
	auto & o = guard.options;
	const auto & standard = ctx.default_config;
	const bool shown = room.place_known and room.trusted;
	// What is being arranged has to be easy to end
	if (const auto s = pc_screens_status(); s and s->first == "arranging")
		if (const auto it = std::ranges::find(guard.boundaries, s->second, &room_guard::boundary::id); it != guard.boundaries.end() and guard.selected != size_t(it - guard.boundaries.begin()))
			room_objects::choose(guard, boxes, {false, size_t(it - guard.boundaries.begin())});
	const auto recorder = pc_recorder_status();
	std::vector<setting> list;
	std::function<void()> later;
	const auto button = [&](const char * id, std::string label, std::string description, std::string text, std::function<void()> action, bool enabled = true, std::string why = "") {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::button,
		        .button_label = std::move(text),
		        .on_click = std::move(action),
		        .enabled = [enabled] { return enabled; },
		        .disabled_tooltip = std::move(why),
		});
	};
	// Asked twice, there is no way back
	static double sure_time = -10;
	static std::string sure_what;
	const auto twice = [&](const std::string & what, const std::string & label, const std::string & again, std::function<void()> action) {
		const bool sure = sure_what == what and ImGui::GetTime() - sure_time < 4;
		return std::pair{sure ? again : label, std::function<void()>([what, sure, action] {
			                 sure_what = what;
			                 sure_time = sure ? -10 : ImGui::GetTime();
			                 if (sure)
				                 action();
		                 })};
	};

	ui::page_header(_("Room"), _("Everything you marked: cutouts show the real thing, walls, boxes and edges warn you.\nA help for moving around, not a safety system: moved furniture, people and pets are not in it."));

	// Where is it?
	const std::string pieces = room.plan ? fmt::format(_F("Floor plan loaded: {} dots, {} lines."), room.plan->dots.size(), room.plan->lines.size()) : room.loading ? _("Loading the floor plan from the PC...")
	                                                                                                                                                                : _("No floor plan from the PC yet.");
	button("##guard_place", shown ? _("Your room is in place") : _("Warnings are hidden"), shown              ? (room.off > passthrough_box::good_match ? fmt::format(_F("It may be about {} cm off: find it again and look around longer, or adjust it."), (room.off + 5) / 10) + "\n" : room.off > 0 ? fmt::format(_F("Lines up to about {} cm."), (room.off + 5) / 10) + " "
	                                                                                                                                                                                                                                                                                                   : "") +
	                                                                                                                    pieces
	                                                                                       : room.place_known ? _("The headset may have moved its coordinates. Look at the lines: if they are still in the right place, say so. Otherwise find your room again.")
	                                                                                                          : _("The place of your room is not known. Look around until the controllers buzz."),
	       _("Find my room"),
	       room.find,
	       recorder.has_value(),
	       _("The recorder on the PC is not running."));
	button("##room_adjust", _("Adjust the room"), _("Shows the saved room over the real one. Drag all of it by hand, or touch corners that you marked."), _("Adjust"), room.adjust, room.place_known, _("Use Find my room first."));
	if (room.place_known and not room.trusted)
		button("##guard_confirm", _("Still in the right place"), "", _("It is right"), room.confirm);
	button("##scan_add", _("Room scan"), recorder ? _("Record another floor, or more detail somewhere. Find my room first, then walk there. Everything you marked stays in place.") + "\n" + _("PC recorder: ") + *recorder : _("The recorder on the PC is not running."), _("Add to it"), room.add_scan, recorder and shown, _("Use Find my room first."));
	if (room.added > 0 and recorder)
	{
		const auto [label, action] = twice("scan", _("Take it out"), _("Press again to take it out"), room.undo_scan);
		button("##scan_undo", _("Last addition"), fmt::format(_F("Recordings added so far: {}"), room.added), label, action);
	}
	render_settings(ctx, "##room_place", list);
	list.clear();

	// What is there
	boxes.layout(); // there is always one
	const auto things = room_objects::all(guard, boxes);
	auto chosen = room_objects::chosen(guard, boxes);
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ui::metrics::card_item_spacing);
	ui::begin_card("##room_things");
	if (ImGui::GetFrameCount() - state.last_frame > 2)
		state.yaw = room.user ? room.user->yaw : 0;
	if (const auto pressed = map(things, chosen, room, boxes.place))
	{
		room_objects::choose(guard, boxes, *pressed);
		if (state.filter and int(room_objects::find(guard, boxes, *pressed)->what) != state.filter - 1)
		{
			state.filter = 0;
			state.count = -1;
		}
		show_in_list(*pressed);
	}
	ui::segmented("##room_zoom", {_("Near"), _("Wider"), _("Everything")}, &state.zoom, {ImGui::GetContentRegionAvail().x, 0});
	object_list(things, chosen, ctx, room);
	ui::row_separator();
	if (ui::button(ICON_FA_HAND, _("Edit by pointing"), ui::button_style::primary, {ImGui::GetContentRegionAvail().x, 0}))
		room.edit();
	add_buttons(ctx, shown, room.mark, [&ctx] { ctx.enter_box_marking(true); });
	ui::end_card();
	ImGui::PopStyleVar();

	// The chosen one
	chosen = room_objects::chosen(guard, boxes);
	if (chosen)
	{
		const ref r = chosen->where;
		object_settings(list, ctx, *chosen, room.floor, nothing, later);
		button("##object_move", _("Position"), _("Hold A, and it follows your hand slowly."), _("Move it by hand"), r.cutout ? ctx.fine_tune : room.move, r.cutout or (chosen->here and shown), _("Use Find my room first."));
		if (r.cutout)
			button("##object_mark", _("Corners"), _("Touch its three corners again, if it is in the wrong place."), _("Mark it again"), [&ctx] { ctx.enter_box_marking(false); });
		const auto [label, action] = twice("object", _("Delete it"), _("Press again to delete"), [&, r] { later = [&, r] {
			room_objects::remove(guard, boxes, r);
			config.save(); }; });
		button("##object_remove", _("Remove"), "", label, action);
		ui::page_header(*chosen->name, type_name(chosen->what));
		render_settings(ctx, "##room_one", list);
		list.clear();
	}

	// For all of them
	const auto toggle = [&](const char * id, std::string label, std::string description, bool & v, bool standard_value) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::toggle,
		        .get_bool = [&v] { return v; },
		        .set_bool = [&v, &config](bool x) { v = x; config.save(); },
		        .default_bool = standard_value,
		});
	};
	const auto slider = [&](const char * id, std::string label, std::string description, float room_guard::settings::* member, float scale, int min, int max, const char * fmt) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::slider,
		        .get_int = [&o, member, scale] { return int(std::lround(o.*member * scale)); },
		        .set_int = [&config, &o, member, scale](int v) { o.*member = v / scale; config.save(); },
		        .v_min = min,
		        .v_max = max,
		        .fmt = fmt,
		        .default_int = int(std::lround(standard.guard.options.*member * scale)),
		});
	};
	const auto & so = standard.guard.options;
	toggle("##box_enabled", _("Cutouts"), _("Show the real room in them. Uses some headset power while enabled."), config.box_enabled, standard.box_enabled);
	toggle("##guard_boundaries", _("Walls, boxes and edges"), _("Show them when you come near."), o.boundaries, so.boundaries);
	toggle("##guard_dots", _("Warning dots"), _("Red circles on real things from your room scan, when you or your hands come near."), o.dots, so.dots);
	toggle("##guard_outline", _("Room outline"), _("Faint lines on the floor around walls and furniture, to find your way."), o.outline, so.outline);
	toggle("##guard_moving", _("Only while you move"), _("Hides walls, dots and the outline when you stay in one place, also those that are set to always. Reaching out from there shows nothing. Cutouts stay."), o.moving_only, so.moving_only);
	if (o.moving_only)
	{
		slider("##guard_moving_speed", _("Moving is faster than"), _("Of your head. Looking around in a seat stays under about 12, walking is over 50."), &room_guard::settings::moving_speed, 100, 10, 100, "%d cm/s");
		slider("##guard_moving_hold", _("Stays after you stop"), "", &room_guard::settings::moving_hold, 1, 0, 120, "%d s");
	}
	slider("##guard_show", _("Appears at"), _("Distance over the floor from your head or a hand. Each thing can have its own."), &room_guard::settings::show, 100, 20, 200, "%d cm");
	slider("##guard_full", _("Full strength at"), "", &room_guard::settings::full, 100, 0, 150, "%d cm");
	slider("##guard_above", _("Reach upwards"), _("Things higher than this above a hand or your eyes don't count: a lamp warns only when you reach for it."), &room_guard::settings::above, 100, 0, 150, "%d cm");
	slider("##guard_boundaries_strength", _("Strength of the lines"), "", &room_guard::settings::boundaries_strength, 100, 10, 100, "%d%%");
	if (o.dots)
		slider("##guard_dots_strength", _("Strength of the dots"), "", &room_guard::settings::dots_strength, 100, 10, 100, "%d%%");
	if (o.outline)
	{
		slider("##guard_outline_strength", _("Strength of the outline"), "", &room_guard::settings::outline_strength, 100, 5, 100, "%d%%");
		slider("##guard_outline_range", _("Range of the outline"), "", &room_guard::settings::outline_range, 10, 10, 100, "%d x 10 cm");
	}
	toggle("##box_find_auto", _("Find my room automatically"), _("Looks for the saved room once when the first stream starts, and tells you when it may have moved later on."), config.find_room_auto, standard.find_room_auto);
	list.push_back({
	        .id = "##find_match",
	        .label = _("Find my room ends at"),
	        .description = _("Smaller needs a longer look around, and is not always reached: then it takes the best after a minute. A takes it earlier. The search at the start always ends early."),
	        .ui = ui_kind::segmented,
	        .get_int = [&config] { return config.find_room_match > 10 ? 0 : config.find_room_match > 5 ? 1
		                                                                                           : 2; },
	        .set_int = [&config](int v) { config.find_room_match = std::array{20, 10, 5}[std::clamp(v, 0, 2)]; config.save(); },
	        .options = [] { return std::vector<std::string>{"2 cm", "1 cm", "0.5 cm"}; },
	        .default_int = 1,
	});
	ui::page_header(_("When they show"), "");
	render_settings(ctx, "##room_all", list);
	list.clear();

	// Suggestions are only drawn on this page, and become boundaries one by one
	toggle("##guard_suggestions", _("Suggested walls"), _("Shows walls and furniture that were found in your room scan, to add them with one press."), o.suggestions, so.suggestions);
	if (o.suggestions and shown and room.suggestions and not room.suggestions->empty())
	{
		auto & s = *room.suggestions;
		size_t & index = *room.suggestion;
		index = std::min(index, s.size() - 1);
		list.push_back({
		        .id = "##guard_suggestion",
		        .label = _("Suggestions from your scan"),
		        .description = _("Drawn in blue in the room while this page is open, the chosen one brighter. They do nothing until you add them."),
		        .ui = ui_kind::combo,
		        .get_int = [&index] { return int(index); },
		        .set_int = [&index](int v) { index = v; },
		        .options = [&s] {
			        std::vector<std::string> res;
			        for (const auto & x: s)
				        res.push_back(x.name);
			        return res; },
		        .title = _("Suggestions from your scan"),
		});
		button("##guard_suggestion_add", _("Use this suggestion"), "", _("Add it"), [&] { later = [&] {
			passthrough_box box = s[index].box;
			boxes.place.move(box);
			if (guard.add(s[index].name, s[index].kind, box, boxes))
			{
				guard.cutout_chosen = false;
				o.boundaries = true;
				s.erase(s.begin() + index);
				config.save();
			} }; }, guard.boundaries.size() < room_guard::max_boundaries);
		button("##guard_suggestion_skip", _("Not this one"), "", _("Skip it"), [&] { later = [&] { s.erase(s.begin() + index); }; });
	}
	// Layouts hold the cutouts
	list.push_back({
	        .id = "##box_layout",
	        .label = _("Layout"),
	        .description = _("A set of cutouts. Only those of the chosen one are shown. Walls, boxes and edges are the same in all."),
	        .ui = ui_kind::combo,
	        .get_int = [&boxes] { return int(boxes.active); },
	        .set_int = [&](int v) { later = [&, v] { boxes.active = v; boxes.selected = 0; state.count = -1; config.save(); }; },
	        .options = [&boxes] {
		        std::vector<std::string> res;
		        for (const auto & x: boxes.layouts)
			        res.push_back(x.name);
		        return res; },
	        .title = _("Layout"),
	});
	button("##box_layout_add", _("New layout"), _("Starts as a copy of this one."), _("Copy to a new layout"), [&] { later = [&] { boxes.add_layout(); config.save(); }; }, boxes.layouts.size() < box_set::max_layouts, fmt::format(_F("At most {} layouts."), box_set::max_layouts));
	if (boxes.layouts.size() > 1)
	{
		const auto [label, action] = twice("layout", _("Remove this layout"), _("Press again to remove"), [&] { later = [&] { boxes.remove_layout(); state.count = -1; config.save(); }; });
		button("##box_layout_remove", _("Remove layout"), _("Also removes the cutouts in it. Other layouts keep theirs."), label, action);
	}
	if (ctx.add_shared_boxes and recorder)
	{
		const bool full = boxes.boxes().size() >= box_set::max_boxes;
		button("##box_shared", _("Cutouts from the PC"), _("Adds the rectangles that were named on the PC, such as monitors. Those with the same name stay as they are."), _("Add"), ctx.add_shared_boxes, boxes.place_valid and not full, full ? fmt::format(_F("At most {} cutouts in a layout."), box_set::max_boxes) : _("Use Find my room first."));
	}
	ui::page_header(_("Suggestions and layouts"), "");
	render_settings(ctx, "##room_more", list);

	if (later)
		later();
}

// The window next to the room while things are changed by pointing at them
void settings_room_editor(const settings_context & ctx, const edit_context & e)
{
	auto & config = ctx.config;
	std::vector<setting> list;
	std::function<void()> later;
	const auto button = [&](const char * id, std::string label, std::string description, std::string text, std::function<void()> action, bool enabled = true) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::button,
		        .button_label = std::move(text),
		        .on_click = std::move(action),
		        .enabled = [enabled] { return enabled; },
		});
	};
	const auto o = e.selected ? room_objects::find(config.guard, config.boxes, *e.selected) : std::nullopt;
	if (o)
	{
		ui::page_header(*o->name, _("Drag it with the trigger, or drag an edge or a dot. Lift it to raise it."));
		object_settings(list, ctx, *o, e.floor, e.remember, later, e.became);
		if (o->what == type::wall)
			list.push_back({
			        .id = "##edit_corners",
			        .label = _("Keep corners together"),
			        .description = _("Walls that meet in a corner stay joined."),
			        .ui = ui_kind::toggle,
			        .get_bool = [&e] { return *e.keep_corners; },
			        .set_bool = [&e](bool v) { *e.keep_corners = v; },
			});
		button("##edit_remove", _("Remove"), _("Undo brings it back."), _("Delete it"), [&] { later = e.remove; });
	}
	else
	{
		ui::page_header(_("Edit in the room"), _("Point at something and pull the trigger to choose it, then drag it or one of its edges.\nOr take hold of anything with the grip. The stick turns it and moves it closer or away."));
		if (not e.place_known and not config.guard.boundaries.empty())
			ImGui::TextWrapped("%s", _("Walls, boxes and edges are not shown: the place of your room is not known. Use Find my room, or say on the Room page that it is right.").c_str());
		ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ui::metrics::card_item_spacing);
		ui::begin_card("##edit_add");
		add_buttons(ctx, e.place_known, e.mark, e.mark_cutout);
		ui::end_card();
		ImGui::PopStyleVar();
	}
	button("##edit_undo", _("Last change"), "", _("Undo"), [&] { later = e.undo; }, e.can_undo);
	button("##edit_done", _("Finished"), _("Or press B."), _("Done"), e.done);
	render_settings(ctx, "##room_editor", list);
	if (later)
		later();
}
} // namespace wivrn::gui
