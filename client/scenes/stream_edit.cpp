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

// The part of the streaming scene for changing boxes, walls and edges by pointing at them, see room_edit.h

#include "stream.h"

#include "application.h"
#include "configuration.h"
#include "constants.h"
#include "gui_settings.h"
#include "render/imgui_impl.h"
#include "render/ui_widgets.h"
#include "stage_changes.h"
#include "utils/i18n.h"

#include <glm/gtc/matrix_access.hpp>
#include <imgui.h>
#include <spdlog/spdlog.h>

using room_edit::handle;

void scenes::stream::open_editor()
{
	editor.emplace();
	editor->stage_changes = stage_changes;
	editor->menu_position = world_gui_position;
	editor->menu_orientation = world_gui_orientation;
	next_gui_status = stream_tab::foveation_settings;
	spdlog::info("Room editor opened");
}

void scenes::stream::close_editor()
{
	if (not editor)
		return;
	auto & config = application::get_config();
	if (editor->drag)
		config.save();
	world_gui_position = editor->menu_position;
	world_gui_orientation = editor->menu_orientation;
	editor.reset();
	spdlog::info("Room editor closed");
}

std::vector<scenes::stream::room_editor::thing> scenes::stream::editor_things() const
{
	auto & config = application::get_config();
	std::vector<room_editor::thing> res;
	for (size_t i = 0; i < config.boxes.boxes().size(); ++i)
		if (config.boxes.boxes()[i].box.valid())
			res.push_back({true, i});
	// Moved in a room that is not where we think it is, a wall would be wrong after the next find
	if (not room_trusted())
		return res;
	for (size_t i = 0; i < config.guard.boundaries.size(); ++i)
		if (config.guard.here(config.guard.boundaries[i], config.boxes))
			res.push_back({false, i});
	return res;
}

passthrough_box scenes::stream::editor_box(const room_editor::thing & t) const
{
	auto & config = application::get_config();
	if (t.cutout)
		return config.boxes.boxes()[t.index].box;
	::passthrough_box b = config.guard.boundaries[t.index].box;
	config.boxes.place.move(b);
	return b;
}

void scenes::stream::editor_put(const room_editor::thing & t, const ::passthrough_box & box)
{
	auto & config = application::get_config();
	if (t.cutout)
		config.boxes.set_box(config.boxes.boxes()[t.index], box);
	else
		config.guard.put(config.guard.boundaries[t.index], box, config.boxes);
}

room_edit::shape scenes::stream::editor_shape(const room_editor::thing & t) const
{
	if (t.cutout)
		return room_edit::shape::cutout;
	switch (application::get_config().guard.boundaries[t.index].kind)
	{
		case room_guard::boundary::shape::wall:
			return room_edit::shape::wall;
		case room_guard::boundary::shape::edge:
			return room_edit::shape::edge;
		default:
			return room_edit::shape::box;
	}
}

void scenes::stream::editor_select(std::optional<room_editor::thing> t)
{
	auto & config = application::get_config();
	editor->selected = t;
	editor->over = handle::none;
	// The settings pages show the same one afterwards
	if (t)
	{
		room_objects::choose(config.guard, config.boxes, {t->cutout, t->index});
		spdlog::info("Room editor: chose {}", t->cutout ? config.boxes.boxes()[t->index].name : config.guard.boundaries[t->index].name);
	}
}

// Several changes of the same kind right after each other, such as those of a slider, count as one
void scenes::stream::editor_remember(const std::string & what)
{
	auto & e = *editor;
	auto & config = application::get_config();
	const double now = ImGui::GetTime();
	const bool same = not what.empty() and what == e.last_change and now - e.last_change_time < 1.5;
	e.last_change = what;
	e.last_change_time = now;
	if (same)
		return;
	if (e.before.size() >= 30)
		e.before.erase(e.before.begin());
	e.before.push_back({config.guard.boundaries, config.boxes.layouts, config.boxes.active});
}

void scenes::stream::editor_undo()
{
	auto & e = *editor;
	auto & config = application::get_config();
	if (e.before.empty())
		return;
	e.drag.reset();
	config.guard.boundaries = std::move(e.before.back().boundaries);
	config.boxes.layouts = std::move(e.before.back().layouts);
	config.boxes.active = e.before.back().active;
	e.before.pop_back();
	e.last_change.clear();
	e.pointed.reset();
	if (const auto things = editor_things(); e.selected and std::ranges::find(things, *e.selected) == things.end())
		editor_select(std::nullopt);
	config.save();
	spdlog::info("Room editor: undone");
}

bool scenes::stream::update_editor(XrTime now, float period)
{
	auto & e = *editor;
	auto & config = application::get_config();
	const auto buzz = [this](float strength) {
		application::haptic_start(get_action("right_haptic").first, XR_NULL_PATH, 30'000'000, 0, strength);
	};
	const XrSpace world = application::space(xr::spaces::world);

	// The headset moved its coordinates: earlier places of the passthrough boxes mean nothing now
	if (e.stage_changes != stage_changes)
	{
		e.stage_changes = stage_changes;
		e.before.clear();
		e.drag.reset();
	}

	const auto head = application::locate_controller(application::space(xr::spaces::view), world, now);
	// The window stands to the left, not in front of what is being changed
	if (head and not e.placed)
	{
		glm::vec3 ahead = head->second * glm::vec3{0, 0, -1};
		const float yaw = std::atan2(-ahead.x, -ahead.z) + glm::radians(38.f);
		world_gui_orientation = glm::angleAxis(yaw, glm::vec3{0, 1, 0});
		world_gui_position = head->first + world_gui_orientation * glm::vec3{0, -0.1, -1};
		e.placed = true;
	}

	const bool cancel = application::read_action_bool(foveation_cancel).value_or(std::pair{0, false}).second;
	const bool cancel_now = cancel and not e.cancel_held;
	e.cancel_held = cancel;
	const bool trigger = application::read_action_float(get_action("right_trigger").first).value_or(std::pair{0, 0.f}).second > constants::gui::trigger_click_thd;
	const bool pressed_trigger = trigger and not e.trigger_held;
	e.trigger_held = trigger;
	// The grip takes hold of what it points at, without choosing it first
	const float squeeze = application::read_action_float(get_action("right_squeeze").first).value_or(std::pair{0, 0.f}).second;
	const bool grip = squeeze > (e.grab_held ? 0.4f : 0.7f);
	const bool grabbed = grip and not e.grab_held and not trigger;
	e.grab_held = grip;
	const bool pressed = pressed_trigger or grabbed;
	e.floor = floor_plan() ? floor_plan()->floor + config.boxes.place.shift.y : 0;

	const auto things = editor_things();
	const auto exists = [&](const std::optional<room_editor::thing> & t) { return t and std::ranges::find(things, *t) != things.end(); };
	if (not exists(e.selected))
	{
		if (e.drag)
			config.save();
		e.selected.reset();
		e.drag.reset();
	}

	const auto aim = application::locate_controller(application::space(xr::spaces::aim_right), world, now);
	if (aim)
	{
		const auto [offset_position, offset_orientation] = input->offset[xr::spaces::aim_right];
		const glm::mat3 m = glm::mat3_cast(aim->second * offset_orientation);
		e.ray = {aim->first + m * offset_position, -glm::column(m, 2)};
	}

	// Does the controller point at the window?
	const bool list_open = ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId | ImGuiPopupFlags_AnyPopupLevel);
	const glm::vec3 from = glm::conjugate(world_gui_orientation) * (e.ray.from - world_gui_position), dir = glm::conjugate(world_gui_orientation) * e.ray.dir;
	const float reach = -from.z / dir.z;
	const glm::vec3 there = from + dir * reach;
	const auto & layer = imgui_ctx->layers()[0];
	const glm::vec2 half{constants::stream::editor_width / layer.vp_size.x * layer.size.x / 2, constants::stream::editor_height / layer.vp_size.y * layer.size.y / 2};
	const bool at_window = aim and reach > 0 and std::abs(there.x) < half.x and std::abs(there.y) < half.y;
	// A press belongs to where it began
	if (not(trigger or grip) or pressed)
		e.on_window = at_window or list_open;

	if (cancel_now and e.drag)
	{
		// Put back what is being dragged
		editor_undo();
		buzz(1);
		return e.on_window;
	}
	if (cancel_now and not list_open)
	{
		next_gui_status = stream_tab::settings;
		return e.on_window;
	}

	if (e.drag)
	{
		auto & d = *e.drag;
		const auto t = *e.selected;
		const auto s = editor_shape(t);
		if (const auto stick = application::read_action_vec2(get_action("right_scroll").first))
		{
			const auto live = [](float v) { return std::abs(v) < 0.2f ? 0 : v; };
			d.reach = std::clamp(d.reach * std::pow(3.f, live(stick->second.y) * period), 0.05f, 15.f);
			if (d.what == handle::body)
				d.turned -= live(stick->second.x) * 1.2f * period;
		}
		if (aim)
		{
			auto box = d.move(s, e.ray, editor_box(t));
			if (s == room_edit::shape::wall)
			{
				auto [left, right] = room_edit::ends(box);
				// An end near a corner that does not move along jumps onto it
				if (d.what == handle::left or d.what == handle::right)
				{
					glm::vec3 & end = d.what == handle::left ? left : right;
					float best = room_edit::snap;
					glm::vec3 to = end;
					for (const auto & other: things)
					{
						if (other == t or editor_shape(other) != s or std::ranges::any_of(e.joints, [&](const auto & j) { return j.boundary == other.index; }))
							continue;
						const auto [l, r] = room_edit::ends(editor_box(other));
						for (const auto & q: {l, r})
							if (const float a = room_edit::apart(q, end); a < best)
							{
								best = a;
								to = q;
							}
					}
					end = to;
					box = room_edit::between(box, left, right);
					std::tie(left, right) = room_edit::ends(box);
				}
				for (size_t i = 0; i < e.joints.size(); ++i)
				{
					const auto & j = e.joints[i];
					auto [l, r] = room_edit::ends(e.joint_start[i]);
					// Two ends of the same wall can be joined: start from what the other one made of it
					for (size_t k = 0; k < i; ++k)
						if (e.joints[k].boundary == j.boundary)
							std::tie(l, r) = room_edit::ends(editor_box({false, j.boundary}));
					(j.left ? l : r) = j.with_left ? left : right;
					editor_put({false, j.boundary}, room_edit::between(e.joint_start[i], l, r));
				}
			}
			if (s != room_edit::shape::cutout and s != room_edit::shape::edge)
				editor_align(t, d, box, things);
			editor_put(t, box);
		}
		if (not(*e.held_by_grip ? grip : trigger))
		{
			const auto b = editor_box(t);
			const bool same = glm::distance(b.origin, d.start.origin) < 0.004f and std::abs(b.yaw - d.start.yaw) < 0.005f and std::abs(b.width - d.start.width) + std::abs(b.depth - d.start.depth) + std::abs(b.above - d.start.above) + std::abs(b.below - d.start.below) < 0.004f;
			if (same)
				// Only a click: a trembling hand must not move anything
				editor_undo();
			else
			{
				config.save();
				spdlog::info("Room editor: changed {}", t.cutout ? config.boxes.boxes()[t.index].name : config.guard.boundaries[t.index].name);
			}
			e.drag.reset();
			buzz(0.4);
		}
		return false;
	}

	// What does it point at? The dots of the chosen thing first, then the nearest thing. One around the user only if there is nothing else
	const auto had = std::pair{e.pointed, e.over};
	e.pointed.reset();
	e.over = handle::none;
	if (aim and not e.on_window)
	{
		if (e.selected)
			if (const auto [h, distance] = room_edit::pick_handle(editor_box(*e.selected), editor_shape(*e.selected), e.ray); h != handle::none)
			{
				e.pointed = e.selected;
				e.over = h;
				e.reach = distance;
			}
		float best = INFINITY;
		for (const auto & t: things)
			if (e.over == handle::none)
				if (const auto h = room_edit::hit(editor_box(t), e.ray))
					if (const float rank = h->first + (h->second ? 1000 : 0); rank < best)
					{
						best = rank;
						e.pointed = t;
						e.reach = h->first;
					}
		if (e.pointed and e.over == handle::none)
			if (const auto [h, distance] = room_edit::pick_edge(editor_box(*e.pointed), editor_shape(*e.pointed), e.ray); h != handle::none)
			{
				e.over = h;
				e.reach = distance;
			}
	}
	if ((e.pointed and std::pair{e.pointed, e.over} != had))
		buzz(0.15);

	if (pressed and not e.on_window and aim)
	{
		if (grabbed and e.pointed and e.pointed != e.selected)
		{
			const auto over = e.over;
			editor_select(e.pointed);
			e.over = over;
		}
		if (e.pointed and e.pointed == e.selected)
		{
			e.held_by_grip = grabbed;
			const auto t = *e.selected;
			const auto s = editor_shape(t);
			const auto box = editor_box(t);
			editor_remember("");
			e.drag = room_edit::drag::begin(box, s, e.over == handle::none ? handle::body : e.over, e.reach, e.ray);
			e.joints.clear();
			e.joint_start.clear();
			if (s == room_edit::shape::wall and e.keep_corners and e.drag->what != handle::top and e.drag->what != handle::bottom)
			{
				const auto [left, right] = room_edit::ends(box);
				for (const auto & other: things)
				{
					if (other == t or editor_shape(other) != s)
						continue;
					const auto b = editor_box(other);
					const auto [l, r] = room_edit::ends(b);
					for (const bool with_left: {true, false})
					{
						if (e.drag->what != handle::body and with_left != (e.drag->what == handle::left))
							continue;
						const glm::vec3 mine = with_left ? left : right;
						for (const bool its_left: {true, false})
							if (room_edit::apart(its_left ? l : r, mine) < room_edit::joined)
							{
								e.joints.push_back({other.index, its_left, with_left});
								e.joint_start.push_back(b);
							}
					}
				}
			}
		}
		else if (not grabbed)
			editor_select(e.pointed);
		buzz(0.6);
	}
	return e.on_window;
}

// Heights jump onto the floor and onto the top or bottom of others nearby
void scenes::stream::editor_align(const room_editor::thing & t, const room_edit::drag & d, ::passthrough_box & box, const std::vector<room_editor::thing> & things) const
{
	const auto [old_bottom, old_top] = room_edit::heights(d.start);
	const auto [bottom, top] = room_edit::heights(box);
	const bool body = d.what == handle::body;
	if (body ? std::abs(bottom - old_bottom) < 1e-4f : d.what != handle::top and d.what != handle::bottom)
		return;
	const float y = d.what == handle::top ? top : bottom;
	float best = 0.05, to = y;
	const auto consider = [&](float q) {
		if (const float a = std::abs(q - y); a < best)
		{
			best = a;
			to = q;
		}
	};
	consider(editor->floor);
	for (const auto & other: things)
	{
		if (other == t or other.cutout)
			continue;
		const auto b = editor_box(other);
		// Only what is around: a house has many heights
		if (room_guard::distance(b, box.origin) > 3)
			continue;
		const auto [low, high] = room_edit::heights(b);
		consider(low);
		consider(high);
	}
	if (body)
		box.origin.y += to - y;
	else if (d.what == handle::top)
		room_edit::set_top(box, to);
	else
		room_edit::set_bottom(box, to);
}

std::vector<room_guard::mark> scenes::stream::editor_marks() const
{
	const auto & e = *editor;
	auto & config = application::get_config();
	const auto to_room = config.boxes.place.inverse();
	std::vector<room_guard::mark> res;
	// What is chosen comes last, over the rest. If there are too many lines, the dots must not be the ones that are missing
	for (const auto & t: editor_things())
	{
		const bool enabled = t.cutout ? config.boxes.boxes()[t.index].enabled : config.guard.boundaries[t.index].enabled;
		const float strength = e.pointed == t or e.selected == t ? 1 : enabled ? 0.55
		                                                                       : 0.25;
		const uint32_t colour = e.selected == t ? room_guard::colour(0.1, 1, 0.25, strength) : t.cutout                                                             ? room_guard::colour(0.25, 0.65, 1, strength)
		                                                                               : config.guard.boundaries[t.index].kind == room_guard::boundary::shape::zone ? room_guard::colour(0.75, 0.4, 1, strength)
		                                                                                                                                                            : room_guard::colour(1, 0.45, 0, strength);
		auto box = editor_box(t);
		to_room.move(box);
		room_guard::draw(res, box, colour, false);
	}
	constexpr size_t most = guard_view::max_moving - 100;
	if (res.size() > most)
		res.resize(most);
	const auto dot = [&](glm::vec3 p, float size, uint32_t colour) {
		size = std::max(size, 0.02f * glm::distance(p, e.ray.from) * size / 0.05f);
		p = to_room(p);
		res.push_back({p, size, p, colour});
	};
	if (e.selected)
	{
		const auto box = editor_box(*e.selected);
		const auto s = editor_shape(*e.selected);
		const handle held = e.drag ? e.drag->what : e.over;
		for (handle h: room_edit::handles(s))
			dot(room_edit::handle_position(box, s, h), h == held ? 0.08 : 0.05, h == held ? room_guard::colour(1, 1, 1) : room_guard::colour(0.1, 1, 0.25));
	}
	else if (e.pointed and e.over != handle::none and not e.on_window)
		dot(room_edit::handle_position(editor_box(*e.pointed), editor_shape(*e.pointed), e.over), 0.06, room_guard::colour(1, 1, 1));
	if (not e.on_window and (e.drag or e.pointed))
		dot(e.ray.at(e.drag ? e.drag->reach : e.reach), 0.02, room_guard::colour(1, 1, 1));
	return res;
}

void scenes::stream::gui_room_editor()
{
	auto & e = *editor;
	auto & config = application::get_config();
	const auto ctx = make_settings_context();
	const auto guard_ctx = guard_settings();
	// Marking borrows the same place in the menu. It comes back here
	const auto mark = [this](auto && begin) {
		return [this, begin](auto... kind) {
			close_editor();
			back_to_editor = true;
			begin(kind...);
		};
	};
	const wivrn::gui::edit_context edit{
	        .selected = e.selected ? std::optional(room_objects::ref{e.selected->cutout, e.selected->index}) : std::nullopt,
	        .place_known = guard_ctx.place_known and guard_ctx.trusted,
	        .floor = e.floor,
	        .can_undo = not e.before.empty() and not e.drag,
	        .keep_corners = &e.keep_corners,
	        .remember = [this](const std::string & what) { editor_remember(what); },
	        .became = [this, &config] {
		        if (const auto o = room_objects::chosen(config.guard, config.boxes))
			        editor_select(room_editor::thing{o->where.cutout, o->where.index}); },
	        .undo = [this] { editor_undo(); },
	        .remove = [this, &config] {
		        editor_remember("");
		        room_objects::remove(config.guard, config.boxes, {editor->selected->cutout, editor->selected->index});
		        editor_select(std::nullopt);
		        config.save(); },
	        .done = [this] { next_gui_status = stream_tab::settings; },
	        .mark_cutout = mark([ctx] { ctx.enter_box_marking(true); }),
	        .mark = [this, &config, begin = mark(guard_ctx.mark)](room_guard::boundary::shape kind) {
		        if (kind != room_guard::boundary::shape::zone)
			        return begin(kind);
		        editor_remember("");
		        if (add_zone())
			        editor_select(room_editor::thing{false, config.guard.selected}); },
	};

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, {20, 20});
	ImGui::BeginChild("Main", {0, 0});
	ImGui::SetCursorPosY(20);
	wivrn::gui::settings_room_editor(ctx, edit);
	ImGui::EndChild();
	ImGui::PopStyleVar();
}
