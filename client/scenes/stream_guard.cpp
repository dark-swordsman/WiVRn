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


// The part of the streaming scene for warnings about the real room, see room_guard.h

#include "stream.h"

#include "application.h"
#include "configuration.h"
#include "constants.h"
#include "gui_settings.h"
#include "render/imgui_impl.h"
#include "stage_changes.h"
#include "utils/pc_property.h"
#include "utils/i18n.h"

#include <spdlog/spdlog.h>

namespace
{
// Kept between streams, for as long as the app runs
room_guard::trust still_there;
std::optional<room_guard::plan> plan;

} // namespace

const room_guard::plan * scenes::stream::floor_plan() const
{
	const auto & room = application::get_config().boxes;
	return plan and room.place_valid and plan->room == room.room ? &*plan : nullptr;
}

void scenes::stream::guard_room_found()
{
	still_there.found();
}

bool scenes::stream::room_trusted() const
{
	return still_there();
}

room_guard::body scenes::stream::body_now(XrTime now) const
{
	room_guard::body who;
	const XrSpace world = application::space(xr::spaces::world);
	for (auto [i, space]: {std::pair{0, xr::spaces::view}, std::pair{1, xr::spaces::grip_left}, std::pair{2, xr::spaces::grip_right}})
		if (auto place = application::locate_controller(application::space(space), world, now))
			who.parts[i] = place->first;
	return who;
}

bool scenes::stream::update_guard(XrTime now)
{
	auto & config = application::get_config();
	auto & set = config.guard;
	const auto & room = config.boxes;
	const double seconds = now * 1e-9;
	const float passed = guard_time ? std::clamp(float((now - guard_time) * 1e-9), 0.f, 0.1f) : 0;
	guard_time = now;

	room_guard::body who = body_now(now);
	still_there.update(seconds, stage_changes, who.parts[0]);

	if (auto p = guard_pc.take())
	{
		plan = std::move(p);
		plan->drop_known(set.boundaries);
		guard_shown.clear();
		guard_suggestion = 0;
	}

	// Something was added to the saved room, or taken out: its name stays, its floor plan does not
	if (now - plan_age_time > 2'000'000'000)
	{
		plan_age_time = now;
		if (auto age = pc_property("debug.roomscan.plan"); not age.empty() and age != plan_age)
		{
			if (not plan_age.empty())
			{
				spdlog::info("The saved room changed on the PC");
				plan.reset();
				guard_pc.again();
			}
			plan_age = std::move(age);
		}
	}

	const bool page = gui_status == stream_tab::settings and current_settings_page == settings_page::room;
	const bool known = room.place_valid and still_there();
	if (known)
	{
		if (not guard_known)
			spdlog::info("Room warnings: the place of the room is known");
		guard_told = false;
	}
	else
	{
		if (guard_known)
			spdlog::info("Room warnings hidden: the place of the room is not known any more");
		// Somebody who relies on them has to know that they are gone. At the start, give the search for the room some time
		if (not guard_begin)
			guard_begin = now;
		if (set.any() and not guard_told and not scan and gui_status == stream_tab::hidden and (guard_known or now - guard_begin > 30'000'000'000))
		{
			guard_told = true;
			show_toast(_("Room warnings are off: the place of your room is not known.\nPress both thumbsticks and choose \"Find my room\""), true);
		}
	}
	guard_known = known;

	if (room.place_valid and (page or set.options.dots or set.options.outline) and not floor_plan() and not scan and wivrn::gui::pc_recorder_status())
		guard_pc.want(seconds);

	// The scanner must not see them. While something is touched or moved, only what belongs to it is shown
	if (editor and not scan)
	{
		if (not guard)
			guard.emplace(device, defoveator->get_renderpass());
		const auto marks = editor_marks();
		static const std::vector<room_guard::boundary> none;
		return guard->prepare(set, room, who, true, none, std::nullopt, &marks);
	}
	if (scan or tool or marking or not room.place_valid or (not known and not page and not guard_tool) or not(set.any() or page or guard_tool))
		return false;

	const auto to_room = room.place.inverse();
	for (auto & p: who.parts)
		if (p)
			p = to_room(*p);

	const bool everything = page or guard_tool;
	set.update(who, room, passed, everything);

	if (not guard)
		guard.emplace(device, defoveator->get_renderpass());
	if (const auto * p = floor_plan(); p and guard_shown != p->room)
	{
		guard->set_plan(*p);
		guard_shown = p->room;
	}
	static const std::vector<room_guard::boundary> none;
	return guard->prepare(set, room, who, everything, page and plan and set.options.suggestions ? plan->suggestions : none, guard_suggestion);
}

void scenes::stream::draw_guard(uint32_t view, const std::array<XrPosef, view_count> & pose, const std::array<XrFovf, view_count> & fov, const std::array<XrPosef, view_count> & eyes)
{
	guard->draw(command_buffer, view, pose[view], eyes[view], fov[view]);
}

wivrn::gui::guard_context scenes::stream::guard_settings()
{
	const auto head = application::locate_controller(application::space(xr::spaces::view), application::space(xr::spaces::world), instance.now());
	const glm::vec3 ahead = head ? head->second * glm::vec3{0, 0, -1} : glm::vec3{0, 0, -1};
	return {
	        .place_known = application::get_config().boxes.place_valid,
	        .trusted = still_there(),
	        .plan = floor_plan(),
	        .floor = floor_plan() ? floor_plan()->floor + application::get_config().boxes.place.shift.y : 0,
	        .user = head ? std::optional(level_pose{.yaw = std::atan2(-ahead.x, -ahead.z), .shift = head->first}) : std::nullopt,
	        .loading = guard_pc.loading(),
	        .suggestions = floor_plan() ? &plan->suggestions : nullptr,
	        .suggestion = &guard_suggestion,
	        .confirm = [] {
		        spdlog::info("Room warnings: the user says that the room is in the right place");
		        still_there.found(); },
	        .find = [this] { start_scan(true, false); },
	        .add_scan = [this] { start_scan(false, false, true); },
	        .added = [&] {
		        int added = 0;
		        sscanf(plan_age.c_str(), "%*s %d", &added);
		        return added; }(),
	        .undo_scan = [] { spdlog::info("scanroom undo"); },
	        .edit = [this] { open_editor(); },
	        .mark = [this](room_guard::boundary::shape kind) {
		        guard_tool = boundary_tool{.kind = kind};
		        next_gui_status = stream_tab::foveation_settings; },
	        .move = [this] {
		        auto & config = application::get_config();
		        if (const auto * b = config.guard.current(); b and config.guard.here(*b, config.boxes))
		        {
			        guard_tool = boundary_tool{.kind = b->kind, .moving = true, .box = b->box};
			        config.boxes.place.move(guard_tool->box);
			        next_gui_status = stream_tab::foveation_settings;
		        } },
	};
}

// Walls in a row: every corner after the first saves a wall from the corner before. Returns true when the row is finished
bool scenes::stream::gui_wall_row(std::optional<glm::vec3> tip, bool ok, bool cancel, bool cancel_state, float floor, float top, float bottom, XrTime now, const std::function<passthrough_box(glm::vec3, glm::vec3, float, float)> & wall)
{
	constexpr float snap = 0.12; // metres to the first corner
	constexpr XrTime long_press = 600'000'000;
	auto & t = *guard_tool;
	auto & config = application::get_config();
	const auto buzz = [this](bool good) {
		application::haptic_start(get_action("right_haptic").first, XR_NULL_PATH, good ? 50'000'000 : 400'000'000, 0, 0.7);
	};
	const auto flat = [](glm::vec3 a, glm::vec3 b) {
		return std::hypot(a.x - b.x, a.z - b.z);
	};

	// On stairs or another floor: the wall reaches from the lower of the two floors to the usual height over the upper one
	float here = 0;
	if (auto head = application::locate_controller(application::space(xr::spaces::view), application::space(xr::spaces::world), now))
		here = room_guard::standing_on(head->first.y - floor);
	const float low = t.floors.empty() ? here : std::min(t.floors.back(), here), high = t.floors.empty() ? here : std::max(t.floors.back(), here);

	t.top = std::clamp(t.top + top, t.bottom + 0.05f, 4.f);
	t.bottom = std::clamp(t.bottom + bottom, -1.f, t.top - 0.05f);

	bool done = false;
	if (cancel)
		t.cancel_since = now;
	else if (t.cancel_since and not cancel_state)
		done = true;
	else if (t.cancel_since and now - *t.cancel_since > long_press and not t.points.empty())
	{
		// Take the last corner back, and the wall that ended there. Nothing else can change the list while this tool is open
		if (t.points.size() > 1)
		{
			config.guard.selected = config.guard.boundaries.size() - 1;
			spdlog::info("Wall taken back: {}", config.guard.current()->name);
			config.guard.remove_current();
			config.save();
		}
		t.points.pop_back();
		t.floors.pop_back();
		t.full = false;
		t.cancel_since.reset();
		buzz(true);
	}

	// Back at the first corner: use exactly that one, and the row is complete
	const bool closing = tip and t.points.size() > 2 and flat(*tip, t.points.front()) < snap;
	const glm::vec3 corner = closing ? t.points.front() : tip.value_or(glm::vec3{0});
	if (tip)
		t.box = t.points.empty() ? passthrough_box::from_points(*tip, *tip, *tip, {.above = 0.01, .below = 0.01, .front = 0.01, .sides = 0.01}) : wall(t.points.back(), corner, floor + low + t.bottom, floor + high + t.top);
	if (tip and ok and not t.cancel_since)
	{
		bool good = t.points.empty();
		if (not good and t.box.width >= passthrough_box::min_width)
		{
			good = save_boundary("Wall", room_guard::boundary::shape::wall, t.box);
			t.full = not good;
		}
		if (good)
		{
			t.points.push_back(corner);
			t.floors.push_back(here);
		}
		buzz(good);
		done = good and closing;
	}

	if (t.points.empty())
		ImGui::TextUnformatted(_S("One end of the first wall, at any height"));
	else if (closing)
		ImGui::TextUnformatted(_S("Back at the first corner: A closes the row and finishes"));
	else
		ImGui::TextUnformatted(fmt::format(_F("The next corner. Walls so far: {}"), t.points.size() - 1).c_str());
	ImGui::TextUnformatted(_S("Touch it with the front tip of the right controller, then press A"));
	if (t.points.empty())
		ImGui::TextUnformatted(_S("Press B to cancel"));
	else
		ImGui::TextUnformatted(_S("B: finish. Hold B: take the last corner back"));
	if (t.full)
		ImGui::TextUnformatted(fmt::format(_F("At most {} boundaries."), room_guard::max_boundaries).c_str());
	ImGui::TextUnformatted(fmt::format(_F("Next wall: from {:.0f} to {:.0f} cm above the floor (left and right stick)"), (low + t.bottom) * 100, (high + t.top) * 100).c_str());
	return done;
}

bool scenes::stream::save_boundary(const char * name, room_guard::boundary::shape kind, const passthrough_box & box)
{
	auto & config = application::get_config();
	if (not config.guard.add(name, kind, box, config.boxes))
		return false;
	config.guard.options.boundaries = true;
	config.guard.cutout_chosen = false;
	config.save();
	spdlog::info("Boundary saved: {}, {} of them", config.guard.current()->name, config.guard.boundaries.size());
	if (plan)
		plan->drop_known(config.guard.boundaries);
	return true;
}

void scenes::stream::gui_boundary_tool(XrTime predicted_display_time, float predicted_display_period)
{
	using shape = room_guard::boundary::shape;
	auto & t = *guard_tool;
	auto & config = application::get_config();
	const auto aim = application::locate_controller(application::space(xr::spaces::aim_right), application::space(xr::spaces::world), predicted_display_time);
	std::optional<glm::vec3> tip;
	if (aim)
		tip = aim->first + glm::mat3_cast(aim->second) * input->offset[xr::spaces::aim_right].first;

	const bool ok_state = application::read_action_bool(foveation_ok).value_or(std::pair{0, false}).second;
	const bool cancel_state = application::read_action_bool(foveation_cancel).value_or(std::pair{0, false}).second;
	const bool ok = ok_state and not t.ok_held;
	const bool cancel = cancel_state and not t.cancel_held;
	const bool holding = ok_state and not t.ok_new;
	t.ok_held = ok_state;
	if (not ok_state)
		t.ok_new = false;
	t.cancel_held = cancel_state;

	const auto stick = [&](XrAction action) {
		// 50 cm/s
		return application::read_action_float(action).value_or(std::pair{0, 0.f}).second * 0.5f * predicted_display_period;
	};

	std::optional<bool> closed; // empty: B closes it
	ImGui::PushFont(nullptr, constants::gui::font_size_large);
	if (not tip)
		ImGui::TextUnformatted(_S("Hold the right controller where the headset can see it"));

	if (not config.boxes.place_valid)
	{
		// Coordinates changed meanwhile
		next_gui_status = stream_tab::settings;
	}
	else if (t.moving)
	{
		// A quarter of the speed of the controller, like the boxes
		constexpr float speed = 0.25;
		if (holding and aim)
		{
			if (t.grab)
			{
				t.box.origin += (aim->first - t.grab->first) * speed;
				const glm::vec3 a = t.grab->second * glm::vec3{0, 0, -1}, b = aim->second * glm::vec3{0, 0, -1};
				if (std::hypot(a.x, a.z) > 0.3f and std::hypot(b.x, b.z) > 0.3f)
					t.box.yaw += std::remainder(std::atan2(-b.x, -b.z) - std::atan2(-a.x, -a.z), float(2 * M_PI)) * speed;
			}
			t.grab = aim;
		}
		else
			t.grab.reset();
		// Other coordinates of the headset would make this meaningless, checked above
		if (auto * b = config.guard.current())
			config.guard.put(*b, t.box, config.boxes);
		ImGui::TextUnformatted(_S("Hold A and move the right controller: the boundary follows slowly"));
		ImGui::TextUnformatted(_S("B: save and close"));
		if (cancel)
			config.save();
	}
	else
	{
		// Corners: an edge has two, a box has three. Walls go on until the user ends them
		const size_t corners = t.kind == shape::box ? 3 : 2;
		const float floor = floor_plan() ? floor_plan()->floor + config.boxes.place.shift.y : 0;
		const auto from = [&](glm::vec3 a, glm::vec3 b, std::optional<glm::vec3> back) {
			if (not back)
			{
				// Thin, away from the user
				glm::vec3 side = glm::cross(b - a, glm::vec3{0, 1, 0});
				side.y = 0;
				const float length = glm::length(side);
				if (length < 1e-4f)
					side = {0, 0, 1};
				else
					side /= length;
				if (auto head = application::locate_controller(application::space(xr::spaces::view), application::space(xr::spaces::world), predicted_display_time))
					if (glm::dot(side, head->first - a) > 0)
						side = -side;
				back = a + side * 0.04f;
			}
			passthrough_box box = passthrough_box::from_points(a, b, *back, {.above = 0.02, .below = 0.02, .front = 0, .sides = 0});
			if (t.kind == shape::box)
			{
				const auto head = application::locate_controller(application::space(xr::spaces::view), application::space(xr::spaces::world), predicted_display_time);
				const float level = head ? room_guard::standing_on(head->first.y - floor) : 0;
				// Something above the feet stands on the floor of the user, something below them on the recorded one
				box.below = std::max(box.origin.y - floor - (box.origin.y - floor > level ? level : 0), 0.02f);
			}
			return box;
		};

		if (t.kind == shape::wall)
			closed = gui_wall_row(tip, ok, cancel, cancel_state, floor, stick(settings_adjust), stick(foveation_distance), predicted_display_time, [&](glm::vec3 a, glm::vec3 b, float bottom, float top) {
				auto box = from(a, b, std::nullopt);
				// The touched height does not matter
				box.above = top - box.origin.y;
				box.below = box.origin.y - bottom;
				return box;
			});
		else if (t.points.size() < corners)
		{
			const std::string what[] = {
			        t.kind == shape::box ? _("One front corner, at the top") : _("One end of the edge"),
			        t.kind == shape::box ? _("The other front corner") : _("The other end of the edge"),
			        _("Anywhere on the back edge"),
			};
			ImGui::Text("%d/%d  %s", int(t.points.size()) + 1, int(corners), what[t.points.size()].c_str());
			ImGui::TextUnformatted(_S("Touch it with the front tip of the right controller, then press A"));
			ImGui::TextUnformatted(_S("Press B to cancel"));
			if (tip)
			{
				t.box = t.points.empty() ? passthrough_box::from_points(*tip, *tip, *tip, {.above = 0.01, .below = 0.01, .front = 0.01, .sides = 0.01}) : from(t.points[0], t.points.size() > 1 ? t.points[1] : *tip, t.points.size() > 1 ? tip : std::nullopt);
				if (ok)
				{
					// The next corner must make a real shape
					const bool good = t.points.empty() or (t.points.size() == 1 ? t.box.width >= passthrough_box::min_width : t.box.valid());
					if (good)
						t.points.push_back(*tip);
					application::haptic_start(get_action("right_haptic").first, XR_NULL_PATH, good ? 50'000'000 : 400'000'000, 0, 0.7);
				}
			}
		}
		else
		{
			if (t.kind != shape::edge)
			{
				t.box.above = std::clamp(t.box.above + stick(settings_adjust), -t.box.below + 0.05f, 4.f);
				t.box.below = std::clamp(t.box.below - stick(foveation_distance), -t.box.above + 0.05f, 4.f);
				ImGui::TextUnformatted(fmt::format(_F("Right stick: top, {:.0f} cm above the floor"), (t.box.origin.y + t.box.above - floor) * 100).c_str());
				ImGui::TextUnformatted(fmt::format(_F("Left stick: bottom, {:.0f} cm above the floor"), (t.box.origin.y - t.box.below - floor) * 100).c_str());
			}
			ImGui::TextUnformatted(_S("Press A to save or B to cancel"));
			if (ok)
			{
				save_boundary(t.kind == shape::box ? "Box" : "Edge", t.kind, t.box);
				next_gui_status = stream_tab::settings;
				application::haptic_start(get_action("right_haptic").first, XR_NULL_PATH, 50'000'000, 0, 0.7);
			}
		}
	}
	ImGui::PopFont();

	// The tool is closed when the gui status changes
	if (closed.value_or(cancel))
		next_gui_status = stream_tab::settings;
}
