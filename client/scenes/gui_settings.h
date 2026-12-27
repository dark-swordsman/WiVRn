/*
 * WiVRn VR streaming
 * Copyright (C) 2026  Guillaume Meunier <guillaume.meunier@centraliens.net>
 * Copyright (C) 2026  Patrick Nicolas <patricknicolas@laposte.net>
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

#pragma once

#include "room_guard.h"

#include <functional>
#include <optional>

class configuration;
class imgui_context;

namespace xr
{
class instance;
class session;
class system;
} // namespace xr

namespace wivrn::gui
{

// what the shared settings pages need, in the lobby or the in-stream window
struct settings_context
{
	configuration & config;
	const configuration & default_config;
	xr::instance & instance;
	xr::session & session;
	xr::system & system;
	imgui_context & imgui_ctx;

	// streaming: connection-time settings are disabled, in-stream controls appear
	bool in_game = false;

	std::optional<bool> server_hid_forwarding;

	// in-stream hooks, empty in the lobby
	std::function<void()> on_streaming_changed;          // refresh rate / spacewarp / bitrate
	std::function<void()> enter_foveation_adjust;        // thumbstick foveation sub-mode
	std::function<void()> on_foveation_override_changed; // foveation override toggled
	std::function<void(bool)> enter_box_marking;         // mark the corners of the selected passthrough box, true: of a new one
	std::function<void(bool)> start_scan_recording;      // record passthrough and head tracking for a room scan, true: only to find the saved room
	std::function<void()> add_shared_boxes;              // ask the PC for the rectangles other programs named
	std::function<void()> check_points;                  // touch known points, to measure how well the room was found
	std::function<void()> fine_tune;                     // move the box by hand
	std::function<void()> show_room;                     // draw the saved room over the real one, and move it by hand
	std::function<void()> save_scanned_room;             // make the last recording the saved room
	std::function<void()> edit_room;                     // change boxes and boundaries by pointing at them
};

// what the window of the room editor needs
struct edit_context
{
	named_box * cutout = nullptr; // one of these two is selected, or nothing
	room_guard::boundary * boundary = nullptr;
	bool place_known = false;
	bool can_undo = false;
	bool * keep_corners = nullptr;
	std::function<void(const std::string &)> remember; // before each change, with a name for the kind of change
	std::function<void()> undo;
	std::function<void()> remove;
	std::function<void()> done;
	std::function<void()> mark_cutout;
	std::function<void(room_guard::boundary::shape)> mark;
};

// what the page about warnings needs from the stream
struct guard_context
{
	bool place_known = false; // the room was found
	bool trusted = false; // and nothing suspicious has happened since
	const room_guard::plan * plan = nullptr;
	bool loading = false;
	std::vector<room_guard::boundary> * suggestions = nullptr;
	size_t * suggestion = nullptr;
	std::function<void()> confirm;
	std::function<void()> find;
	std::function<void()> edit;
	std::function<void(room_guard::boundary::shape)> mark;
	std::function<void()> move;
};

void settings_video(const settings_context &);
void settings_streaming(const settings_context &);
void settings_post_processing(const settings_context &);
void settings_audio(const settings_context &);
void settings_devices(const settings_context &);
bool settings_tracking(const settings_context &);
void settings_system(const settings_context &);
void settings_theme(const settings_context &);
void settings_passthrough_box(const settings_context &);
void settings_boundaries(const settings_context &, const guard_context &);
void settings_room_editor(const settings_context &, const edit_context &);
void settings_debug(const settings_context &);
// What the room scan recorder on the PC is doing, empty if it is not running
std::optional<std::string> pc_recorder_status();

} // namespace wivrn::gui
