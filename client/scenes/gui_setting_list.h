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

// One row per setting: see gui_settings.cpp. Also used by gui_room.cpp

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace wivrn::gui
{
struct settings_context;

enum class ui_kind
{
	toggle,
	slider,
	segmented,
	combo,
	combo_multi,
	button,
};

// one declarative setting, `enabled` greys the row out without hiding it
struct setting
{
	const char * id; // stable imgui id
	std::string label;
	std::string description;
	ui_kind ui = ui_kind::toggle;

	std::function<bool()> get_bool;
	std::function<void(bool)> set_bool;

	std::function<int()> get_int;
	std::function<void(int)> set_int;
	int v_min = 0;
	int v_max = 0;

	std::function<bool(int)> get_multi;
	std::function<void(int, bool)> set_multi;

	std::string fmt;
	std::function<std::vector<std::string>()> options;
	std::string title; // combo modal title

	std::string button_label;       // ui_kind::button
	std::function<void()> on_click; // ui_kind::button

	std::optional<bool> default_bool;               // reset target for toggles
	std::optional<int> default_int;                 // reset target for slider/segmented/combo
	std::optional<std::vector<char>> default_multi; // reset target for multicombo

	std::function<bool()> enabled;
	std::string disabled_tooltip; // shown on a disabled row
};

void render_settings(const settings_context & ctx, const char * card_id, const std::vector<setting> & list);
} // namespace wivrn::gui
