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

// A room recording ends when the user presses A, or by itself after 30 minutes. It is kept in both cases.

#include <algorithm>
#include <cstdint>
#include <cstdlib>

struct recording_limit
{
	static constexpr int64_t minutes = 30;
	static constexpr int64_t warning = 60; // seconds before the end

	static int64_t seconds()
	{
#ifndef __ANDROID__
		// Tests in the simulated headset don't wait for half an hour
		if (const char * s = std::getenv("WIVRN_SIM_RECORDING_SECONDS"))
			return std::max(1, atoi(s));
#endif
		return minutes * 60;
	}

	// Show the message, for 6 seconds. Times in nanoseconds
	static bool warn(int64_t now, int64_t end)
	{
		const int64_t left = end - now, s = 1'000'000'000;
		return left <= warning * s and left > (warning - 6) * s;
	}
};
