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

// Tells the simulated headset's test runner where every button of the menus is and where the controller points,
// through the hooks that Dear ImGui has for test programs. Written to $WIVRN_SIM_PROPERTIES/ui a few times a second:
// "pointer <x> <y>", then "<x0> <y0> <x1> <y1> <enabled> <label>" for each visible item. Not part of the headset app.
// WiVRn's own buttons only pass on a number made from their text: the runner lists the texts it wants in .../labels.
// The runner can also use an item without pointing at it: .../do holds "press|scroll first|last <label>". The item then
// does what it always does when it is pressed; .../done gets "ok" or "disabled", and nothing if there is no such item.

#include <chrono>
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <imgui.h>
#include <imgui_internal.h>
#include <fstream>
#include <string>
#include <vector>

namespace
{
std::string items;
int frame = -1;
ImGuiContext * current = nullptr;
std::chrono::steady_clock::time_point written;
std::vector<std::string> wanted;
std::string verb, which, target, answer;

void new_frame(ImGuiContext * ctx)
{
	const auto now = std::chrono::steady_clock::now();
	const char * folder = std::getenv("WIVRN_SIM_PROPERTIES");
	if (folder)
	{
		const std::string path = folder;
		if (not answer.empty())
		{
			std::ofstream(path + "/done.new") << answer << '\n';
			rename((path + "/done.new").c_str(), (path + "/done").c_str());
			answer.clear();
			target.clear();
		}
		if (std::ifstream order(path + "/do"); order)
		{
			order >> verb >> which >> std::ws;
			std::getline(order, target);
			remove((path + "/do").c_str());
		}
	}
	if (folder and not items.empty() and now - written > std::chrono::milliseconds(25))
	{
		written = now;
		const std::string path = std::string(folder) + "/ui";
		if (FILE * f = fopen((path + ".new").c_str(), "w"))
		{
			fprintf(f, "pointer %.1f %.1f\n%s", ctx->IO.MousePos.x, ctx->IO.MousePos.y, items.c_str());
			fclose(f);
			wanted.clear();
			std::ifstream labels(std::string(folder) + "/labels");
			for (std::string l; std::getline(labels, l);)
				wanted.push_back(l);
			rename((path + ".new").c_str(), path.c_str());
		}
	}
	items.clear();
	frame = ctx->FrameCount;
	current = ctx;
}
} // namespace

static void add(ImGuiContext * ctx, ImRect r, const char * label, bool disabled)
{
	const ImRect & clip = ctx->CurrentWindow->ClipRect;
	if (not clip.Overlaps(r))
		return;
	r.ClipWith(clip);
	char text[64];
	snprintf(text, sizeof(text), "%.1f %.1f %.1f %.1f %d ", r.Min.x, r.Min.y, r.Max.x, r.Max.y, not disabled);
	items += text;
	for (const char * c = label; *c; ++c)
		items += *c == '\n' ? ' ' : *c;
	items += '\n';
}

void ImGuiTestEngineHook_ItemAdd(ImGuiContext * ctx, ImGuiID id, const ImRect & bb, const ImGuiLastItemData *)
{
	if (ctx->FrameCount != frame or ctx != current)
		new_frame(ctx);
	if (id == 0 or not ctx->CurrentWindow)
		return;
	if (not target.empty() and (answer.empty() or which == "last") and ImHashStr(target.c_str(), 0, ctx->CurrentWindow->IDStack.back()) == id)
	{
		const bool disabled = ctx->CurrentItemFlags & ImGuiItemFlags_Disabled;
		answer = disabled and verb == "press" ? "disabled" : "ok";
		if (verb == "scroll")
			ImGui::ScrollToRect(ctx->CurrentWindow, bb);
		else if (not disabled)
			ImGui::ActivateItemByID(id);
	}
	for (const auto & label: wanted)
		if (ImHashStr(label.c_str(), 0, ctx->CurrentWindow->IDStack.back()) == id)
			add(ctx, bb, label.c_str(), ctx->CurrentItemFlags & ImGuiItemFlags_Disabled);
}

void ImGuiTestEngineHook_ItemInfo(ImGuiContext * ctx, ImGuiID, const char * label, ImGuiItemStatusFlags)
{
	if (label and ctx->CurrentWindow)
		add(ctx, ctx->LastItemData.Rect, label, ctx->LastItemData.ItemFlags & ImGuiItemFlags_Disabled);
}

void ImGuiTestEngineHook_Log(ImGuiContext *, const char *, ...) {}

const char * ImGuiTestEngine_FindItemDebugLabel(ImGuiContext *, ImGuiID)
{
	return nullptr;
}
