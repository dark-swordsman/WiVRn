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

// Short messages from the PC: system properties set over adb. The simulated headset (docs/simulated-headset.md)
// is not an Android device: there they are files in $WIVRN_SIM_PROPERTIES.

#include <string>

#ifdef __ANDROID__
#include <sys/system_properties.h>
#else
#include <cstdlib>
#include <fstream>
#endif

inline std::string pc_property(const char * name)
{
#ifdef __ANDROID__
	char value[PROP_VALUE_MAX]{};
	__system_property_get(name, value);
	return value;
#else
	std::string value;
	if (const char * folder = std::getenv("WIVRN_SIM_PROPERTIES"))
		std::getline(std::ifstream(std::string(folder) + "/" + name), value);
	return value;
#endif
}
