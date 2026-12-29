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
#include "utils/pc_property.h"

#include <spdlog/spdlog.h>

namespace
{
// Kept between streams, for as long as the app runs
room_guard::trust still_there;
room_guard::motion moving;
std::optional<room_guard::plan> plan;
int room_off = 0; // how far off the room may be, in mm, 0: not known

} // namespace

const room_guard::plan * scenes::stream::floor_plan() const
{
	const auto & room = application::get_config().boxes;
	return plan and room.place_valid and plan->room == room.room ? &*plan : nullptr;
}

void scenes::stream::guard_room_found(int off)
{
	room_off = off;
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
	moving.update(seconds, who.parts[0], set.options.moving_speed);
	if (const bool m = moving(seconds, set.options.moving_hold); m != set.moving)
	{
		set.moving = m;
		if (set.options.moving_only)
			spdlog::info("Room warnings: the user {}", m ? "moves" : "has not moved for a while");
	}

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
	const bool adjusting = tool and tool->what == room_tool::kind::room;
	const bool known = room.place_valid and still_there();
	if (known)
	{
		if (not guard_known)
			moving.wake(seconds); // show where they are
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

	if (room.place_valid and (page or adjusting or set.options.dots or set.options.outline) and not floor_plan() and not scan and wivrn::gui::pc_recorder_status())
		guard_pc.want(seconds);

	const auto load_plan = [&] {
		if (not guard)
			guard.emplace(device, defoveator->get_renderpass());
		if (const auto * p = floor_plan(); p and guard_shown != p->room)
		{
			guard->set_plan(*p);
			guard_shown = p->room;
		}
	};

	// The scanner must not see them. While something is touched or moved, only what belongs to it is shown
	if (editor and not scan)
	{
		if (not guard)
			guard.emplace(device, defoveator->get_renderpass());
		const auto marks = editor_marks();
		static const std::vector<room_guard::boundary> none;
		return guard->prepare(set, room, who, true, none, std::nullopt, &marks);
	}
	if (adjusting and room.place_valid and not scan)
	{
		// All of it at the place the user is moving it to
		const level_pose place = level_pose{tool->moved.yaw, tool->moved.shift} * room.place;
		for (auto & p: who.parts)
			if (p)
				p = place.inverse()(*p);
		load_plan();
		const auto marks = adjust_marks();
		static const std::vector<room_guard::boundary> none;
		return guard->prepare(set, room, who, true, none, std::nullopt, &marks, &place);
	}
	if (scan or tool or marking or not room.place_valid or (not known and not page and not guard_tool) or not(set.any() or page or guard_tool))
		return false;

	const auto to_room = room.place.inverse();
	for (auto & p: who.parts)
		if (p)
			p = to_room(*p);

	const bool everything = page or guard_tool;
	set.update(who, room, passed, everything);

	load_plan();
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
	        .off = room_off,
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
	        .adjust = make_settings_context().show_room,
	        .add_scan = [this] { start_scan(false, false, true); },
	        .added = [&] {
		        int added = 0;
		        sscanf(plan_age.c_str(), "%*s %d", &added);
		        return added; }(),
	        .undo_scan = [] { spdlog::info("scanroom undo"); },
	        .edit = [this] { open_editor(); },
	        .mark = [this](room_guard::boundary::shape kind) {
		        if (kind == room_guard::boundary::shape::zone)
		        {
			        add_zone();
			        return;
		        }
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

bool scenes::stream::add_zone()
{
	auto & config = application::get_config();
	const auto head = application::locate_controller(application::space(xr::spaces::view), application::space(xr::spaces::world), instance.now());
	if (not head)
		return false;
	const float floor = floor_plan() ? floor_plan()->floor + config.boxes.place.shift.y : 0;
	const glm::vec3 ahead = head->second * glm::vec3{0, 0, -1};
	constexpr float size = 1.4;
	passthrough_box box{.yaw = std::atan2(-ahead.x, -ahead.z), .width = size, .depth = size, .above = 2.2, .below = 0, .front = 0, .sides = 0};
	box.origin = head->first + room_edit::turn(box.yaw) * glm::vec3{0, 0, size / 2};
	box.origin.y = floor + room_guard::standing_on(head->first.y - floor);
	if (not config.guard.add("Screens", room_guard::boundary::shape::zone, box, config.boxes))
		return false;
	config.guard.cutout_chosen = false;
	config.save();
	spdlog::info("Screen zone saved: {}", config.guard.current()->name);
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

// Corners of everything that was marked, in our coordinates, as if the room had not been moved yet
std::vector<glm::vec3> scenes::stream::room_corners() const
{
	using shape = room_guard::boundary::shape;
	auto & config = application::get_config();
	std::vector<glm::vec3> res;
	if (not config.boxes.place_valid)
		return res;
	for (const auto & b: config.guard.boundaries)
		if (b.kind != room_guard::boundary::shape::zone and config.guard.here(b, config.boxes))
		{
			auto box = b.box;
			config.boxes.place.move(box);
			std::ranges::copy(room_edit::corners(box, b.kind == shape::wall ? room_edit::shape::wall : b.kind == shape::edge ? room_edit::shape::edge
			                                                                                                                 : room_edit::shape::box),
			                  std::back_inserter(res));
		}
	for (const auto & b: config.boxes.boxes())
		if (b.anchored and b.box.valid())
			std::ranges::copy(room_edit::corners(b.box, room_edit::shape::cutout), std::back_inserter(res));
	return res;
}

// In room coordinates: the room is drawn where the user has moved it
std::vector<room_guard::mark> scenes::stream::adjust_marks() const
{
	const auto & t = *tool;
	auto & config = application::get_config();
	const auto to_room = config.boxes.place.inverse();
	std::vector<room_guard::mark> res;
	for (const auto & b: config.guard.boundaries)
		if (b.kind != room_guard::boundary::shape::zone and config.guard.here(b, config.boxes))
			room_guard::draw(res, b.box, room_guard::colour(1, 0.45, 0, b.enabled ? 0.8 : 0.4), false);
	for (const auto & b: config.boxes.boxes())
		if (b.anchored and b.box.valid())
		{
			auto box = b.box;
			to_room.move(box);
			room_guard::draw(res, box, room_guard::colour(0.25, 0.65, 1, 0.8), false);
		}
	// If there are too many lines, the dots must not be the ones that are missing
	constexpr size_t most = guard_view::max_moving - 100;
	if (res.size() > most)
		res.resize(most);
	const auto dot = [&](glm::vec3 p, float size, uint32_t colour) {
		p = to_room(p);
		res.push_back({p, size, p, colour});
	};
	for (size_t i = 0; i < std::min<size_t>(t.touched.size(), 50); ++i)
		dot(t.touched[i].map, 0.04, room_guard::colour(0.1, 1, 0.25));
	if (t.corner)
		dot(*t.corner, 0.05, room_guard::colour(1, 1, 1));
	return res;
}

// Moving the whole room by hand: hold the grip (or A) and it follows slowly, or touch corners that were marked
void scenes::stream::adjust_room(XrTime now, float period, std::optional<std::pair<glm::vec3, glm::quat>> aim, std::optional<glm::vec3> tip)
{
	auto & t = *tool;
	auto & config = application::get_config();
	const auto buzz = [this](float strength, XrDuration duration = 50'000'000) {
		application::haptic_start(get_action("right_haptic").first, XR_NULL_PATH, duration, 0, strength);
	};
	if (t.stage_changes != stage_changes)
	{
		// What was done so far belongs to other coordinates
		show_toast(_("The headset moved its coordinates: find your room again"), true);
		next_gui_status = stream_tab::settings;
		return;
	}
	const auto remember = [&] {
		if (t.before.size() >= 50)
			t.before.erase(t.before.begin());
		t.before.push_back({t.moved, t.touched});
	};
	const auto turn_around = [&](glm::vec3 pivot, float turn, glm::vec3 shift) {
		t.moved.shift = room_edit::turn(turn) * (t.moved.shift - pivot) + pivot + shift;
		t.moved.yaw += turn;
	};

	const bool ok = application::read_action_bool(foveation_ok).value_or(std::pair{0, false}).second;
	if (not ok)
		t.ok_held = false;
	const float squeeze = application::read_action_float(get_action("right_squeeze").first).value_or(std::pair{0, 0.f}).second;
	const bool hold = (ok and not t.ok_held) or squeeze > (t.holding ? 0.4f : 0.7f);
	if (hold and aim)
	{
		// At a quarter of the speed of the controller, which makes small moves easy. Heights stay
		constexpr float speed = 0.25;
		if (not t.holding)
			remember();
		else if (t.grab)
		{
			glm::vec3 shift = (aim->first - t.grab->first) * speed;
			shift.y = 0;
			const glm::vec3 a = t.grab->second * glm::vec3{0, 0, -1}, b = aim->second * glm::vec3{0, 0, -1};
			float turn = 0;
			if (std::hypot(a.x, a.z) > 0.3f and std::hypot(b.x, b.z) > 0.3f)
				turn = std::remainder(std::atan2(-b.x, -b.z) - std::atan2(-a.x, -a.z), float(2 * M_PI)) * speed;
			// Around the controller, so what is close to it stays close
			turn_around(aim->first, turn, shift);
			t.touched.clear();
		}
		t.holding = true;
		t.grab = aim;
	}
	else
	{
		t.grab.reset();
		if (not hold)
			t.holding = false;
	}

	const auto stick = application::read_action_vec2(get_action("right_scroll").first).value_or(std::pair{0, XrVector2f{0, 0}}).second;
	const auto live = [](float v) { return std::abs(v) < 0.3f ? 0 : v; };
	const float x = live(stick.x), y = live(stick.y);
	if (not hold and (x != 0 or y != 0))
	{
		if (not t.stick_held)
			remember();
		t.stick_held = true;
		const auto head = application::locate_controller(application::space(xr::spaces::view), application::space(xr::spaces::world), now);
		// Mostly one direction at a time: 3 degrees or 4 cm in a second
		if (std::abs(x) > std::abs(y))
		{
			if (head)
				turn_around(head->first, -x * glm::radians(3.f) * period, {0, 0, 0});
			t.touched.clear();
		}
		else
			t.moved.shift.y += y * 0.04f * period;
	}
	else if (x == 0 and y == 0)
		t.stick_held = false;

	const level_pose moved{t.moved.yaw, t.moved.shift};
	t.corner.reset();
	if (tip and not hold)
	{
		// Seen from above: the height at which a wall is touched does not matter
		float best = 0.4;
		for (const auto & c: room_corners())
		{
			const glm::vec3 q = moved(c);
			if (const float d = std::hypot(q.x - tip->x, q.z - tip->z) + 0.1f * std::abs(q.y - tip->y); d < best)
			{
				best = d;
				t.corner = c;
			}
		}
	}
	const bool trigger = application::read_action_float(get_action("right_trigger").first).value_or(std::pair{0, 0.f}).second > constants::gui::trigger_click_thd;
	if (trigger and not t.trigger_held)
	{
		if (t.corner)
		{
			remember();
			std::erase_if(t.touched, [&](const auto & p) { return glm::distance(p.map, *t.corner) < 0.01f; });
			t.touched.push_back({*t.corner, *tip});
			std::tie(t.moved.yaw, t.moved.shift) = room_edit::fit(t.touched, t.moved.yaw, t.moved.shift);
			spdlog::info("Room adjusted by a touch, {} so far", t.touched.size());
			t.message.clear();
			buzz(0.7);
		}
		else
		{
			t.message = _("No marked corner within 40 cm of the controller");
			buzz(1, 400'000'000);
		}
	}
	t.trigger_held = trigger;

	// B: a short press saves, a long one takes the last change back
	const bool cancel = application::read_action_bool(foveation_cancel).value_or(std::pair{0, false}).second;
	bool done = false;
	if (cancel and not t.cancel_held)
		t.cancel_since = now;
	else if (t.cancel_since and not cancel)
		done = true;
	else if (t.cancel_since and now - *t.cancel_since > 600'000'000)
	{
		t.cancel_since.reset();
		if (not t.before.empty())
		{
			std::tie(t.moved, t.touched) = t.before.back();
			t.before.pop_back();
			spdlog::info("Room adjustment: undone");
			buzz(0.7);
		}
	}
	t.cancel_held = cancel;

	const level_pose by{t.moved.yaw, t.moved.shift};
	t.box = t.start;
	by.move(t.box);

	const auto head = application::locate_controller(application::space(xr::spaces::view), application::space(xr::spaces::world), now);
	ImGui::TextUnformatted(_S("Grip: hold it and move, the whole room follows slowly"));
	ImGui::TextUnformatted(_S("Right stick: turn it, or move it up and down"));
	ImGui::TextUnformatted(t.touched.empty() ? _S("Trigger: touch a real corner that you marked, the room jumps there") : t.touched.size() == 1 ? _S("Now touch another one, far away: that corrects the turn")
	                                                                                                                                            : fmt::format(_F("Corners touched: {}. More make it better"), t.touched.size()).c_str());
	ImGui::TextUnformatted(_S("B: save and close. Hold B: undo"));
	ImGui::TextUnformatted(fmt::format(_F("Moved {:.1f} cm, turned {:.1f} degrees"), head ? glm::distance(by(head->first), head->first) * 100 : 0, glm::degrees(t.moved.yaw)).c_str());
	ImGui::TextUnformatted(t.message.empty() ? wivrn::gui::pc_recorder_status().value_or(_("PC recorder: not running")).c_str() : t.message.c_str());

	if (not done)
		return;
	if (glm::length(t.moved.shift) > 0.0005f or std::abs(t.moved.yaw) > 0.0002f)
	{
		spdlog::info("scanshift {:.6f} {:.5f} {:.5f} {:.5f}", t.moved.yaw, t.moved.shift.x, t.moved.shift.y, t.moved.shift.z);
		// The PC looks for patterns in the corrections of the box it knows
		if (const auto * b = config.boxes.current(); b and b->piano)
			spdlog::info("scanadjust {:.5f} {:.5f} {:.5f} {:.5f} {:.5f} {:.5f} {:.5f} {:.5f}", b->box.origin.x, b->box.origin.y, b->box.origin.z, b->box.yaw, t.box.origin.x, t.box.origin.y, t.box.origin.z, t.box.yaw);
		config.boxes.moved_by_hand(by);
		if (config.boxes.place_valid)
			guard_room_found();
		config.save();
	}
	next_gui_status = stream_tab::settings;
}
