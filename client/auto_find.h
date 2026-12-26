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

#pragma once

// Decides when to look for the saved room without being asked, and when to suggest it.
// It never moves anything itself. No OpenXR in here: tested by tools/auto_find_test.cpp

#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <glm/glm.hpp>
#include <optional>
#include <string>

struct auto_find
{
	// What the recorder on the PC says about the saved room
	struct pc_state
	{
		std::string room; // saved room, empty if there is none
		long long found_by = 0; // process id of the app that found it, 0 if nobody did

		// "<unix time> <room or -> <pid or ->". Nothing if it is older than 20 seconds: the recorder is gone
		static std::optional<pc_state> parse(const std::string & text, long long now)
		{
			long long when = 0;
			char room[40]{}, pid[16]{};
			if (sscanf(text.c_str(), "%lld %39s %15s", &when, room, pid) != 3 or std::llabs(now - when) >= 20)
				return std::nullopt;
			pc_state res;
			if (std::string(room) != "-")
				res.room = room;
			res.found_by = atoll(pid);
			return res;
		}
	};

	struct input
	{
		double now = 0; // seconds
		bool enabled = false; // the setting
		bool idle = false; // the user is in the stream: no menu, no tool, no recording
		std::optional<pc_state> pc;
		long long pid = 0; // our process
		uint32_t stage_changes = 0;
		std::optional<glm::vec3> head; // empty while tracking is lost
	};

	enum class action
	{
		none,
		find, // start looking for the room
		suggest, // ask the user to do it
	};

	static constexpr double settle = 3; // wait after the stream starts, so the user can see what happens
	static constexpr double startup = 60; // after that, starting on our own would interrupt a game
	static constexpr double lost_time = 3; // tracking lost for this long: the headset may put us somewhere else
	static constexpr double pause = 60; // between two suggestions
	static constexpr float jump = 0.3f; // metres between two frames, more than a head can move
	static constexpr float speed = 3; // and metres per second, for when frames were skipped: a jump often comes with a pause

	// Kept for as long as the app runs
	bool tried = false;

	action update(const input & in)
	{
		if (not begin)
		{
			begin = in.now;
			if (not seen_changes)
				seen_changes = in.stage_changes;
		}
		watch(in);

		if (not in.enabled or not in.idle or not in.pc or in.pc->room.empty())
			return action::none;

		if (not tried)
		{
			if (in.pc->found_by == in.pid)
				tried = true; // found by hand already
			else if (in.now - *begin > startup)
			{
				// Too late to do it unasked. Coordinates usually survive a restart, so only say something if they moved
				tried = true;
			}
			else
			{
				if (in.now - *begin < settle or not in.head)
					return action::none;
				tried = true;
				moved = false;
				return action::find;
			}
		}

		if (not moved or not in.head or in.now - moved_at < 2 or (suggested and in.now - *suggested < pause))
			return action::none;
		moved = false;
		suggested = in.now;
		return action::suggest;
	}

	// The room was found: whatever happened before no longer matters
	void found()
	{
		tried = true;
		moved = false;
	}

	// A new stream started. The app is still the same
	void restart()
	{
		begin.reset();
		last.reset();
		lost_since.reset();
	}

private:
	std::optional<double> begin;
	std::optional<uint32_t> seen_changes;
	bool moved = false;
	double moved_at = 0;
	std::optional<double> suggested;
	std::optional<std::pair<double, glm::vec3>> last;
	std::optional<double> lost_since;

	void watch(const input & in)
	{
		const auto note = [&] { moved = true; moved_at = in.now; };
		if (in.stage_changes != *seen_changes)
		{
			seen_changes = in.stage_changes;
			note();
		}
		if (in.head)
		{
			if (last and in.now - last->first < 1 and glm::length(*in.head - last->second) > jump + speed * (in.now - last->first))
				note();
			if (lost_since and in.now - *lost_since > lost_time)
				note();
			lost_since.reset();
			last = {in.now, *in.head};
		}
		// Frames stop while the headset is not worn: that alone is not a loss of tracking
		else if (not lost_since or in.now - last_call > 1)
			lost_since = in.now;
		last_call = in.now;
	}
	double last_call = 0;
};
