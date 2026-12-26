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

// How many times the headset has moved its stage space (our coordinates) since the app started.
// Counted for the whole app: it can also happen in the lobby.

#include <atomic>
#include <cstdint>
#include <openxr/openxr.h>
#include <spdlog/spdlog.h>

inline std::atomic<uint32_t> stage_changes = 0;

inline void on_reference_space_change(const XrEventDataReferenceSpaceChangePending & e)
{
	if (e.referenceSpaceType != XR_REFERENCE_SPACE_TYPE_STAGE)
		return;
	++stage_changes;
	// The recorder on the PC reads the first two words. The rest is where the new space is in the old one, if the headset knows
	const auto & p = e.poseInPreviousSpace;
	spdlog::info("scanspace changed {} {:.5f} {:.5f} {:.5f} {:.6f} {:.6f} {:.6f} {:.6f}",
	             e.poseValid ? "pose" : "nopose",
	             p.position.x,
	             p.position.y,
	             p.position.z,
	             p.orientation.x,
	             p.orientation.y,
	             p.orientation.z,
	             p.orientation.w);
}
