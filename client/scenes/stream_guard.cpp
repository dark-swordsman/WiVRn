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

bool scenes::stream::update_guard(XrTime now)
{
	auto & config = application::get_config();
	auto & set = config.guard;
	const auto & room = config.boxes;
	const double seconds = now * 1e-9;
	const float passed = guard_time ? std::clamp(float((now - guard_time) * 1e-9), 0.f, 0.1f) : 0;
	guard_time = now;

	const XrSpace world = application::space(xr::spaces::world);
	const auto head = application::locate_controller(application::space(xr::spaces::view), world, now);
	still_there.update(seconds, stage_changes, head ? std::optional(head->first) : std::nullopt);

	if (auto p = guard_pc.take())
	{
		plan = std::move(p);
		plan->drop_known(set.boundaries);
		guard_shown.clear();
		guard_suggestion = 0;
	}

	const bool page = gui_status == stream_tab::settings and current_settings_page == settings_page::boundaries;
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
	if (scan or tool or marking or not room.place_valid or (not known and not page and not guard_tool) or not(set.any() or page or guard_tool))
		return false;

	const auto to_room = room.place.inverse();
	room_guard::body who;
	if (head)
		who.parts[0] = to_room(head->first);
	for (auto [i, space]: {std::pair{1, xr::spaces::grip_left}, std::pair{2, xr::spaces::grip_right}})
		if (auto hand = application::locate_controller(application::space(space), world, now))
			who.parts[i] = to_room(hand->first);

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
	return guard->prepare(set, room, who, everything, page and plan ? plan->suggestions : none, guard_suggestion);
}

void scenes::stream::draw_guard(uint32_t view, const std::array<XrPosef, view_count> & pose, const std::array<XrFovf, view_count> & fov, const std::array<XrPosef, view_count> & eyes)
{
	guard->draw(command_buffer, view, pose[view], eyes[view], fov[view]);
}

wivrn::gui::guard_context scenes::stream::guard_settings()
{
	return {
	        .place_known = application::get_config().boxes.place_valid,
	        .trusted = still_there(),
	        .plan = floor_plan(),
	        .loading = guard_pc.loading(),
	        .suggestions = floor_plan() ? &plan->suggestions : nullptr,
	        .suggestion = &guard_suggestion,
	        .confirm = [] {
		        spdlog::info("Room warnings: the user says that the room is in the right place");
		        still_there.found(); },
	        .find = [this] { start_scan(true, false); },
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
		// Corners: a wall and an edge have two, a box has three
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
			if (t.kind != shape::edge)
			{
				box.below = std::max(box.origin.y - floor, 0.02f);
				if (t.kind == shape::wall)
					box.above = std::max(floor + 2 - box.origin.y, 0.02f);
			}
			return box;
		};

		if (t.points.size() < corners)
		{
			const std::string what[] = {
			        t.kind == shape::wall ? _("One end of the wall, at any height") : t.kind == shape::box ? _("One front corner, at the top") : _("One end of the edge"),
			        t.kind == shape::wall ? _("The other end of the wall") : t.kind == shape::box ? _("The other front corner") : _("The other end of the edge"),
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
				const char * const name = t.kind == shape::wall ? "Wall" : t.kind == shape::box ? "Box" : "Edge";
				if (config.guard.add(name, t.kind, t.box, config.boxes))
				{
					config.guard.options.boundaries = true;
					config.save();
					spdlog::info("Boundary saved: {}, {} of them", config.guard.current()->name, config.guard.boundaries.size());
					if (plan)
						plan->drop_known(config.guard.boundaries);
				}
				next_gui_status = stream_tab::settings;
				application::haptic_start(get_action("right_haptic").first, XR_NULL_PATH, 50'000'000, 0, 0.7);
			}
		}
	}
	ImGui::PopFont();

	// The tool is closed when the gui status changes
	if (cancel)
		next_gui_status = stream_tab::settings;
}
