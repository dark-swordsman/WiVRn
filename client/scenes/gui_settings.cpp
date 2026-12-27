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

// each page builds a list of `setting` descriptors, render_settings() draws the matching
// ui:: widget for each, rebuilt every frame so dynamic options/descriptions just work
// same pages serve the lobby and the in-stream window, gated by ctx.in_game

#include "scenes/gui_common.h"

#include "gui_settings.h"

#include "application.h"
#include "configuration.h"
#include "decoder/decoder.h"
#include "render/imgui_impl.h"
#include "render/ui_theme.h"
#include "render/ui_widgets.h"
#include "utils/i18n.h"
#include "utils/pc_property.h"
#include "xr/instance.h"
#include "xr/session.h"
#include "xr/system.h"

#include "imgui.h"

#include <algorithm>
#include <array>
#include <boost/locale.hpp>
#include <cmath>
#include <functional>
#include <locale>
#include <optional>
#include <spdlog/fmt/fmt.h>
#include <string>
#include <tuple>
#include <vector>

namespace ui = wivrn::ui;

namespace
{
constexpr float control_w = ui::metrics::setting_control_width;

float toggle_width()
{
	return ImGui::GetFrameHeight() * ui::metrics::control_height * ui::metrics::toggle_aspect;
}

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

void render_settings(const wivrn::gui::settings_context & ctx, const char * card_id, const std::vector<setting> & list)
{
	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ui::metrics::card_item_spacing);
	ui::begin_card(card_id);

	for (const auto & s: list)
	{
		const bool enabled = s.enabled ? s.enabled() : true;
		ImGui::BeginDisabled(not enabled);

		// stable storage for the reset defaults during this call
		bool def_b = s.default_bool.value_or(false);
		int def_i = s.default_int.value_or(0);
		const bool * dpb = s.default_bool ? &def_b : nullptr;
		const int * dpi = s.default_int ? &def_i : nullptr;
		const std::vector<char> * dpm = s.default_multi ? &s.default_multi.value() : nullptr;

		const ImVec2 row_min = ImGui::GetCursorScreenPos();

		const float w = s.ui == ui_kind::toggle ? toggle_width() + (s.default_bool ? ui::reset_slot_width() : 0) : control_w;
		const float label_bottom = ui::setting_label(s.label, s.description, w);

		switch (s.ui)
		{
			case ui_kind::toggle: {
				bool v = s.get_bool();
				if (ui::toggle(s.id, &v, dpb))
					s.set_bool(v);
				break;
			}
			case ui_kind::slider: {
				int v = s.get_int();
				if (ui::slider_int(s.id, &v, s.v_min, s.v_max, s.fmt.c_str(), {control_w, 0}, dpi))
					s.set_int(v);
				break;
			}
			case ui_kind::segmented: {
				const auto opts = s.options();
				int v = s.get_int();
				if (ui::segmented(s.id, opts, &v, {control_w, 0}, dpi))
					s.set_int(v);
				break;
			}
			case ui_kind::combo: {
				const auto opts = s.options();
				std::vector<ui::combo_item> items;
				for (const auto & o: opts)
					items.push_back({o.c_str()});
				int v = s.get_int();
				if (ui::combo(s.id, s.title, items, &v, control_w, dpi))
					s.set_int(v);
				break;
			}
			case ui_kind::combo_multi: {
				const auto opts = s.options();
				std::vector<ui::combo_item> items;
				std::vector<char> selected;
				for (const auto & o: opts)
					items.push_back({o.c_str()});
				for (size_t i = 0; i < items.size(); ++i)
					selected.push_back(s.get_multi(i));

				if (ui::combo_multi(s.id, s.title, s.title, items, &selected, control_w, dpm))
				{
					// TODO only set the changed value
					for (size_t i = 0; i < items.size(); ++i)
						s.set_multi(i, selected[i]);
				}
				break;
			}
			case ui_kind::button: {
				if (ui::button(s.button_label, ui::button_style::secondary, {control_w, 0}) and s.on_click)
					s.on_click();
				break;
			}
		}

		ImGui::EndDisabled();

		// reserve row height for a multi-line description plus padding, Dummy grows content size
		const float pad = std::max(label_bottom - ImGui::GetCursorPosY(), 0.f) + ui::metrics::label_bottom_pad;
		ImGui::Dummy({0, pad});

		// disabled rows can't fire the widget tooltip hook, do it on the row
		if (not enabled and not s.disabled_tooltip.empty())
		{
			const ImVec2 row_max{row_min.x + ImGui::GetContentRegionAvail().x, ImGui::GetCursorScreenPos().y};
			if (ImGui::IsMouseHoveringRect(row_min, row_max))
				ctx.imgui_ctx.tooltip(s.disabled_tooltip, (row_min + row_max) / 2);
		}
	}

	ui::end_card();
	ImGui::PopStyleVar();
}

// From how far away one box or boundary shows. before, after: around each change
void add_shown_from(std::vector<setting> & list, shown_from & from, float standard, std::function<void()> before, std::function<void()> after)
{
	list.push_back({
	        .id = "##shown_from",
	        .label = _("Appears"),
	        .description = _("When you or your hands come near."),
	        .ui = ui_kind::combo,
	        .get_int = [&from] { return int(from.how); },
	        .set_int = [&from, before, after](int v) { before(); from.how = shown_from::kind(v); after(); },
	        .options = [standard] { return std::vector<std::string>{fmt::format(_F("Like the others ({:.0f} cm)"), standard * 100), _("At its own distance"), _("Always")}; },
	        .title = _("Appears"),
	});
	if (from.how == shown_from::kind::own)
		list.push_back({
		        .id = "##shown_from_own",
		        .label = _("Its own distance"),
		        .ui = ui_kind::slider,
		        .get_int = [&from] { return int(std::lround(from.own * 100)); },
		        .set_int = [&from, before, after](int v) { before(); from.own = std::clamp(v / 100.f, shown_from::min, shown_from::max); after(); },
		        .v_min = int(shown_from::min * 100),
		        .v_max = int(shown_from::max * 100),
		        .fmt = "%d cm",
		        .default_int = int(std::lround(standard * 100)),
		});
}

template <typename Range, typename T>
std::optional<int> index(const Range & range, const T & value)
{
	auto it = std::ranges::find(range, value);
	if (it == range.end())
		return std::nullopt;
	else
		return (it - range.begin());
}

} // namespace

namespace wivrn::gui
{

void settings_video(const settings_context & ctx)
{
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;
	const std::string disconnect_tip = ctx.in_game ? _C("tooltip for disabled settings", "Disconnect to change this setting.") : std::string{};
	std::vector<setting> list;
	const auto rates = ctx.session.get_refresh_rates();

	if (not rates.empty())
	{
		const auto system_managed = rates.size() < 2;
		int default_rate_index = index(rates, default_config.preferred_refresh_rate).value_or(-1) + 1;

		list.push_back({
		        .id = "##refresh",
		        .label = _("Refresh rate"),
		        .description = system_managed
		                               ? _("WiVRn can't directly change the refresh rate on this device. See your device's settings to change the refresh rate.")
		                               : _("Use 'auto' to select the refresh rate based on measured application performance. May cause flicker when a change happens."),
		        .ui = rates.size() < 7 ? ui_kind::segmented : ui_kind::combo,
		        .get_int = [&config, rates] {
			        for (size_t i = 0; i < rates.size(); ++i)
				        if (rates[i] == config.preferred_refresh_rate)
					        return int(i) + 1;
			        return 0; },
		        .set_int = [&ctx, &config, rates](int v) {
			        if (v == 0)
			        {
				        config.preferred_refresh_rate = 0;
				        config.fps_divider = 1;
			        }
			        else
			        {
				        ctx.session.set_refresh_rate(rates[v - 1]);
				        config.preferred_refresh_rate = rates[v - 1];
			        }
			        config.save();
			        if (ctx.on_streaming_changed)
				        ctx.on_streaming_changed(); },
		        .options = [rates] {
			        std::vector<std::string> opts;
			        opts.push_back(_C("automatic refresh rate, use a short string", "Auto"));
			        for (float r: rates)
				        opts.push_back(fmt::format("{}", int(r)));
			        return opts; },
		        .default_int = default_rate_index,
		        .enabled = [system_managed] { return not system_managed; },
		});
	}

	{
		auto view = ctx.system.stereo_view();
		view = application::get_hmd_traits().override_view(view);
		const auto width = view.recommendedImageRectWidth;
		const auto height = view.recommendedImageRectHeight;

		list.push_back({
		        .id = "##resolution",
		        .label = _("Render resolution"),
		        .description = fmt::format(_cF("render resolution", "Pixels rendered per eye ({}x{}). Lower to gain performance."), int(width * config.resolution_scale), int(height * config.resolution_scale)),
		        .ui = ui_kind::slider,
		        .get_int = [&config] { return int(std::lround(config.resolution_scale * 100)); },
		        .set_int = [&config](int v) { config.resolution_scale = v / 100.0; config.save(); },
		        .v_min = 50,
		        .v_max = config.extended_config ? 350 : 150,
		        .fmt = "%d%%",
		        .default_int = int(std::lround(default_config.resolution_scale * 100)),
		        .enabled = [&ctx] { return not ctx.in_game; },
		        .disabled_tooltip = disconnect_tip,
		});
	}

	if (rates.size() > 1 && ctx.instance.has_extension(XR_FB_DISPLAY_REFRESH_RATE_EXTENSION_NAME))
	{
		list.push_back({
		        .id = "##spacewarp",
		        .label = _("Application SpaceWarp"),
		        .description = _("Renders at half the refresh rate. The headset may synthesise frames."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.fps_divider == 2; },
		        .set_bool = [&ctx, &config](bool v) { config.fps_divider = v ? 2 : 1; config.save(); if (ctx.on_streaming_changed) ctx.on_streaming_changed(); },
		        .default_bool = default_config.fps_divider == 2,
		        .enabled = [&config] { return config.preferred_refresh_rate != 0; },
		        .disabled_tooltip = _("Set a refresh rate other than auto to enable this setting."),
		});
	}

	ui::page_header(_cS("page header title", "Video"), _cS("page header subtitle", "Frame rate and resolution."));
	render_settings(ctx, "##video", list);
}

void settings_streaming(const settings_context & ctx)
{
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;
	const std::string disconnect_tip = ctx.in_game ? _C("tooltip for disabled settings", "Disconnect to change this setting.") : std::string{};
	std::vector<setting> list;

	list.push_back({
	        .id = "##foveation",
	        .label = _("Foveated encoding"),
	        .description = config.check_feature(feature::eye_gaze)
	                               ? _("Higher values focus image quality where you look at, improving latency, power efficiency and quality.")
	                               : _("Higher values focus image quality at the center, improving latency, power efficiency and quality."),
	        .ui = ui_kind::slider,
	        .get_int = [&config] { return int(std::lround((1 - config.get_stream_scale()) * 100)); },
	        .set_int = [&config](int v) {
		        if (not config.extended_config)
			        v = std::clamp(v, 30, 80);
		        config.set_stream_scale(1 - v * 0.01);
		        config.save(); },
	        .v_min = 0,
	        .v_max = 80,
	        .fmt = "%d%%",
	        .default_int = int(std::lround((1 - default_config.get_stream_scale()) * 100)),
	        .enabled = [&ctx] { return not ctx.in_game; },
	        .disabled_tooltip = disconnect_tip,
	});

	auto codec_name = [](std::optional<wivrn::video_codec> codec) -> std::string {
		if (not codec)
			return _C("Codec", "Automatic");
		switch (*codec)
		{
			case wivrn::h264:
				return _C("Codec", "H.264");
			case wivrn::h265:
				return _C("Codec", "HEVC (H.265)");
			case wivrn::av1:
				return _C("Codec", "AV1");
			case wivrn::raw:
				break;
		}
		return _C("Codec", "Automatic");
	};

	std::vector<wivrn::video_codec> codecs;
	for (auto capability: wivrn::decoder::supported_codecs())
		if (capability.codec != wivrn::raw)
			codecs.push_back(capability.codec);

	list.push_back({
	        .id = "##codec",
	        .label = _C("setting name", "Video codec"),
	        .description = _("How video is compressed before it is sent to the headset."),
	        .ui = ui_kind::combo,
	        .get_int = [&config, codecs] { return config.codec ? index(codecs, *config.codec).value_or(-1) + 1 : 0; },
	        .set_int = [&config, codecs](int v) {
		        config.codec = v == 0 ? std::nullopt : std::optional(codecs[v - 1]);
		        config.save(); },
	        .options = [codecs, codec_name] {
		        std::vector<std::string> opts;
		        opts.push_back(codec_name(std::nullopt));
		        for (auto c: codecs)
			        opts.push_back(codec_name(c));
		        return opts; },
	        .title = _C("setting name", "Video codec"),
	        .default_int = default_config.codec ? index(codecs, *default_config.codec).value_or(-1) + 1 : 0,
	        .enabled = [&ctx] { return not ctx.in_game; },
	        .disabled_tooltip = disconnect_tip,
	});

	if (config.codec && wivrn::decoder::supports_10bit(*config.codec))
	{
		list.push_back({
		        .id = "##ten_bit",
		        .label = _C("setting name", "10-bit color"),
		        .description = _("Higher color precision, supported by HEVC and AV1."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.bit_depth == 10; },
		        .set_bool = [&config](bool v) { config.bit_depth = v ? 10 : 8; config.save(); },
		        .default_bool = default_config.bit_depth == 10,
		        .enabled = [&ctx] { return not ctx.in_game; },
		        .disabled_tooltip = disconnect_tip,
		});
	}

	const int mb = 1'000'000;
	list.push_back({
	        .id = "##bitrate",
	        .label = _("Bitrate"),
	        .description = _("Video data rate sent to the headset."),
	        .ui = ui_kind::slider,
	        .get_int = [&config] { return int(config.bitrate_bps / mb); },
	        .set_int = [&ctx, &config](int v) { config.bitrate_bps = uint32_t(v) * mb; config.save(); if (ctx.on_streaming_changed) ctx.on_streaming_changed(); },
	        .v_min = 5,
	        .v_max = int(config.max_bitrate() / mb),
	        .fmt = "%d Mbit/s",
	        .default_int = int(default_config.bitrate_bps / mb),
	});

	// in-stream: steer where foveation focuses quality
	if (ctx.in_game)
	{
		list.push_back({
		        .id = "##fov_override",
		        .label = _C("setting name", "Foveation center override"),
		        .description = _("Manually set where image quality is focused, instead of the center or your gaze."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.override_foveation_enable; },
		        .set_bool = [&ctx, &config](bool v) {
			        config.override_foveation_enable = v;
			        config.save();
			        if (ctx.on_foveation_override_changed)
				        ctx.on_foveation_override_changed(); },
		        .default_bool = default_config.override_foveation_enable,
		});
		list.push_back({
		        .id = "##fov_adjust",
		        .label = _C("setting name", "Foveation center"),
		        .description = fmt::format(_F("Height {:.1f} °, distance {:.2f} m"), -config.override_foveation_pitch * 180 / M_PI, config.override_foveation_distance),
		        .ui = ui_kind::button,
		        .button_label = _C("button label to change the foveation center", "Change"),
		        .on_click = [&ctx] { if (ctx.enter_foveation_adjust) ctx.enter_foveation_adjust(); },
		        .enabled = [&config] { return config.override_foveation_enable; },
		        .disabled_tooltip = _("Enable foveation center override to change this setting."),
		});
	}

	ui::page_header(_cS("page header title", "Streaming"), _cS("page header subtitle", "How video is encoded and sent to the headset."));
	render_settings(ctx, "##streaming", list);

	if (wivrn::ui::confirm_modal(
	            "confirm disable in stream gui",
	            _C("confirmation messagebox title", "Disable in-stream window"),
	            _C("confirmation message", "Do you really want to disable the in-stream window?\nYou will not be able to re-open it with the thumbsticks."),
	            _("Yes"),
	            _("No"),
	            true) == 1)
	{
		config.enable_stream_gui = false;
		config.save();
	}
}

void settings_post_processing(const settings_context & ctx)
{
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;
	std::vector<setting> list;

	if (application::get_openxr_post_processing_supported())
	{
		auto flag_name = [](XrCompositionLayerSettingsFlagsFB f) -> std::string {
			switch (f)
			{
				case XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB:
				case XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB:
					return _C("openxr_post_processing", "Normal");
				case XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SUPER_SAMPLING_BIT_FB:
				case XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB:
					return _C("openxr_post_processing", "Quality");
				default:
					return _C("openxr_post_processing", "Disabled");
			}
		};

		auto flag_combo = [&](const char * id, std::string label, std::string desc, std::array<XrCompositionLayerSettingsFlagsFB, 3> flags, XrCompositionLayerSettingsFlagsFB configuration::openxr_post_processing_settings::* member) {
			std::string title = label;
			list.push_back({
			        .id = id,
			        .label = std::move(label),
			        .description = std::move(desc),
			        .ui = ui_kind::combo,
			        .get_int = [&config, flags, member] { return index(flags, config.openxr_post_processing.*member).value_or(0); },
			        .set_int = [&config, flags, member](int v) {
				        config.openxr_post_processing.*member = flags[v];
				        config.save(); },
			        .options = [flags, flag_name] {
				        std::vector<std::string> o;
				        for (auto f: flags)
					        o.push_back(flag_name(f));
				        return o; },
			        .title = std::move(title),
			        .default_int = index(flags, default_config.openxr_post_processing.*member).value_or(0),
			});
		};

		flag_combo("##supersampling", _("Supersampling"), _("Reduce flicker for high contrast edges. Useful when the input resolution is high compared to the headset display."), {0, XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SUPER_SAMPLING_BIT_FB, XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SUPER_SAMPLING_BIT_FB}, &configuration::openxr_post_processing_settings::super_sampling);
		flag_combo("##sharpening", _("Sharpening"), _("Improve clarity of high contrast edges and counteract blur. Useful when the input resolution is low compared to the headset display."), {0, XR_COMPOSITION_LAYER_SETTINGS_NORMAL_SHARPENING_BIT_FB, XR_COMPOSITION_LAYER_SETTINGS_QUALITY_SHARPENING_BIT_FB}, &configuration::openxr_post_processing_settings::sharpening);
	}

	ui::page_header(_S("Post-processing"), _cS("page header subtitle", "OpenXR layer supersampling and sharpening."));
	render_settings(ctx, "##post_processing", list);
}

void settings_audio(const settings_context & ctx)
{
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;
	const std::string disconnect_tip = ctx.in_game ? _C("tooltip for disabled settings", "Disconnect to change this setting.") : std::string{};
	std::vector<setting> list;

	list.push_back({
	        .id = "##microphone",
	        .label = _C("setting name", "Microphone"),
	        .description = _("Stream the headset microphone to the PC."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config] { return config.check_feature(feature::microphone); },
	        .set_bool = [&config](bool v) { config.set_feature(feature::microphone, v); },
	        .default_bool = default_config.check_feature(feature::microphone),
	        .enabled = [&ctx] { return not ctx.in_game; },
	        .disabled_tooltip = disconnect_tip,
	});

#ifdef __ANDROID__
	list.push_back({
	        .id = "##unprocessed",
	        .label = _C("setting name", "Unprocessed audio"),
	        .description = _("Disable audio filters, such as noise cancellation."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config] { return config.mic_unprocessed_audio; },
	        .set_bool = [&config](bool v) { config.mic_unprocessed_audio = v; config.save(); },
	        .default_bool = default_config.mic_unprocessed_audio,
	        .enabled = [&ctx, &config] { return not ctx.in_game and config.check_feature(feature::microphone); },
	        .disabled_tooltip = disconnect_tip,
	});
#endif

	ui::page_header(_cS("page header title", "Audio"), _cS("page header subtitle", "Microphone streamed to the PC."));
	render_settings(ctx, "##audio", list);
}

void settings_devices(const settings_context & ctx)
{
	auto & config = application::get_config();
	auto & default_config = ctx.default_config;
	std::vector<setting> list;

#ifdef __ANDROID__
	list.push_back({
	        .id = "##keyboard",
	        .label = _C("setting name", "Keyboard"),
	        .description = _("Forward the keyboard from the headset to the PC."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config] { return config.forward_keyboard; },
	        .set_bool = [&config](bool v) { config.forward_keyboard = v; config.save(); },
	        .default_bool = default_config.forward_keyboard,
	});

	list.push_back({
	        .id = "##mouse",
	        .label = _C("setting name", "Mouse"),
	        .description = _("Forward the mouse from the headset to the PC."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config] { return config.forward_mouse; },
	        .set_bool = [&config](bool v) { config.forward_mouse = v; config.save(); },
	        .default_bool = default_config.forward_mouse,
	});
#endif

	list.push_back({
	        .id = "##gamepad",
	        .label = _C("setting name", "Gamepad"),
	        .description = _("Forward the gamepad from the headset to the PC."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config] { return config.forward_gamepad; },
	        .set_bool = [&config](bool v) { config.forward_gamepad = v; config.save(); },
	        .default_bool = default_config.forward_gamepad,
	});

	if (ctx.instance.has_extension("XR_VALVE_frame_controller_interaction"))
	{
		list.push_back({
		        .id = "##emulated_gamepad",
		        .label = _C("setting name", "Emulated Gamepad"),
		        .description = _("Double-click both grips to start using your controllers as a gamepad."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.emulated_gamepad; },
		        .set_bool = [&config](bool v) { config.emulated_gamepad = v; config.save(); },
		        .default_bool = default_config.emulated_gamepad,
		});
	}

	ui::page_header(_cS("page header title", "Devices"), _cS("page header subtitle", "Forward input devices to the PC."));
	render_settings(ctx, "##devices", list);

	if (ctx.server_hid_forwarding == false and (config.forward_keyboard or config.forward_mouse or config.forward_gamepad))
		ui::chip(_("The server does not allow forwarded input devices"), ui::chip_style::warning);
}

bool settings_tracking(const settings_context & ctx)
{
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;
	const std::string disconnect_tip = ctx.in_game ? _C("tooltip for disabled settings", "Disconnect to change this setting.") : std::string{};
	std::vector<setting> list, posture_items;

	const posture current_posture = config.get_posture();
	const bool seated = current_posture == posture::seated;
	const float default_height_offset = seated ? configuration::default_height_offset_seated : configuration::default_height_offset_standing;

	posture_items.push_back({
	        .id = "##posture",
	        .label = _C("setting name", "Posture"),
	        .description = _("Posture assumed when a stream connects."),
	        .ui = ui_kind::segmented,
	        .get_int = [seated] { return seated ? 1 : 0; },
	        .set_int = [&config](int v) { config.set_posture(v ? posture::seated : posture::standing); config.save(); },
	        .options = [] { return std::vector<std::string>{_C("posture", "Standing"), _C("posture", "Seated")}; },
	        .default_int = default_config.get_posture() == posture::seated ? 1 : 0,
	});

	posture_items.push_back({
	        .id = "##height_offset",
	        .label = _C("setting name", "Height adjustment"),
	        .description = seated
	                               ? _("Corrects the height reported to the PC when seated, useful for games without native seated support.")
	                               : _("Corrects the height reported to the PC when standing, useful for a miscalibrated floor."),
	        .ui = ui_kind::slider,
	        .get_int = [&config] { return int(std::lround(config.get_height_offset() * 100)); },
	        .set_int = [&config](int v) { config.set_height_offset(v / 100.f); config.save(); },
	        .v_min = -30,
	        .v_max = 70,
	        .fmt = "%d cm",
	        .default_int = int(std::lround(default_height_offset * 100)),
	});

	auto feature_toggle = [&](const char * id, std::string label, std::string desc, feature f) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(desc),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config, f] { return config.check_feature(f); },
		        .set_bool = [&config, f](bool v) { config.set_feature(f, v); },
		        .default_bool = default_config.check_feature(f),
		        .enabled = [&ctx] { return not ctx.in_game; },
		        .disabled_tooltip = disconnect_tip,
		});
	};

	if (ctx.system.hand_tracking_supported())
		feature_toggle("##hand", _C("setting name", "Hand tracking"), _("Track your hands for input when controllers are down."), feature::hand_tracking);

	if (application::get_eye_gaze_supported())
		feature_toggle("##eye", _C("setting name", "Eye tracking"), _("Used by foveated encoding to focus quality where you look."), feature::eye_gaze);

	if (ctx.system.face_tracker_supported() != xr::face_tracker_type::none)
		feature_toggle("##face", _C("setting name", "Face tracking"), _("Stream facial expressions to the PC."), feature::face_tracking);

	const auto body_tracker = ctx.system.body_tracker_supported();

	std::vector<char> body_parts_default;
	std::vector<std::string> body_parts_names;
	std::vector<from_headset::body_part_mask> body_parts_bit;
	for (const auto & [bit, name]: {
	             std::make_pair(from_headset::body_part_mask::chest, _C("virtual body tracker selection", "Chest")),
	             std::make_pair(from_headset::body_part_mask::left_elbow, _C("virtual body tracker selection", "Left elbow")),
	             std::make_pair(from_headset::body_part_mask::right_elbow, _C("virtual body tracker selection", "Right elbow")),
	             std::make_pair(from_headset::body_part_mask::hip, _C("virtual body tracker selection", "Hip")),
	             std::make_pair(from_headset::body_part_mask::left_knee, _C("virtual body tracker selection", "Left knee")),
	             std::make_pair(from_headset::body_part_mask::right_knee, _C("virtual body tracker selection", "Right knee")),
	             std::make_pair(from_headset::body_part_mask::left_foot, _C("virtual body tracker selection", "Left foot")),
	             std::make_pair(from_headset::body_part_mask::right_foot, _C("virtual body tracker selection", "Right foot")),
	     })
	{
		if (body_tracker == xr::body_tracker_type::fb and bit > from_headset::body_part_mask::hip)
			break;
		body_parts_default.push_back((default_config.body_part_mask & std::to_underlying(bit)) != 0);
		body_parts_names.push_back(name);
		body_parts_bit.push_back(bit);
	}

	bool changed = false;
	if (body_tracker != xr::body_tracker_type::none)
	{
		list.push_back({
		        .id = "##body",
		        .label = _C("setting name", "Body tracking"),
		        .description = body_tracker == xr::body_tracker_type::fb or body_tracker == xr::body_tracker_type::meta
		                               ? _("Requires 'Hand and body tracking' to be enabled in the Quest movement tracking settings, otherwise body data will be guessed from controller and headset positions.")
		                               : _("Stream body joint positions to the PC."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.check_feature(feature::body_tracking); },
		        .set_bool = [&config](bool v) { config.set_feature(feature::body_tracking, v); },
		        .default_bool = default_config.check_feature(feature::body_tracking),
		        .enabled = [&ctx] { return not ctx.in_game; },
		        .disabled_tooltip = disconnect_tip,
		});

		list.push_back({
		        .id = "##body_tracking_parts",
		        .label = _C("setting name", "Virtual body trackers"),
		        .description = _("Create virtual tracker devices."),
		        .ui = ui_kind::combo_multi,
		        .get_multi = [&config, &body_parts_bit](int index) {
			        const auto underlying = std::to_underlying(body_parts_bit[index]);
			        return config.body_part_mask & underlying; },
		        .set_multi = [&config, &body_parts_bit, &changed](int index, bool value) {
			        const auto underlying = std::to_underlying(body_parts_bit[index]);
				if (value)
					config.body_part_mask |= underlying;
				else
					config.body_part_mask &= ~underlying;
				config.save();
				changed = true; },
		        .options = [&body_parts_names]() { return body_parts_names; },
		        .title = _C("setting name", "Virtual body trackers"),
		        .default_multi = body_parts_default,
		        .disabled_tooltip = disconnect_tip,
		});
	}

	ui::page_header(_cS("page header title", "Tracking"), _cS("page header subtitle", "Body and input tracking sent to the PC."));
	render_settings(ctx, "##tracking", list);
	render_settings(ctx, "##posture", posture_items);

	return changed;
}

void settings_system(const settings_context & ctx)
{
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;
	std::vector<setting> list;

	auto language_name = [](const std::locale & loc = std::locale()) {
		return boost::locale::pgettext("language selection, replace with the name of the language", "English", loc);
	};
	std::vector<std::tuple<std::string, std::locale, std::string>> languages;
	for (const auto & msg_info: get_locales())
	{
		std::string code = msg_info.language;
		if (not msg_info.country.empty())
			code += "_" + msg_info.country;
		std::locale loc(std::locale(), boost::locale::gnu_gettext::create_messages_facet<char>(msg_info));
		languages.emplace_back(language_name(loc), loc, std::move(code));
	}
	std::ranges::sort(languages, [](auto & l, auto & r) { return std::get<0>(l) < std::get<0>(r); });

	auto language_index = [languages](const configuration & cfg) {
		if (cfg.locale != "")
			for (size_t i = 0; i < languages.size(); ++i)
				if (std::get<2>(languages[i]) == cfg.locale)
					return int(i) + 1;
		return 0;
	};

	list.push_back({
	        .id = "##language",
	        .label = _("Language"),
	        .description = _C("setting name", "Interface language."),
	        .ui = ui_kind::combo,
	        .get_int = [&config, language_index] { return language_index(config); },
	        .set_int = [&config, languages](int v) {
		        config.locale = v == 0 ? "" : std::get<2>(languages[v - 1]);
		        config.save();
		        application::instance().load_locale(); },
	        .options = [languages] {
		        std::vector<std::string> opts;
		        opts.push_back(_C("item in the interface language combobox", "System language"));
		        for (const auto & [lang, loc, code]: languages)
			        opts.push_back(lang);
		        return opts; },
	        .title = _("Language"),
	        .default_int = language_index(default_config),
	});

#ifdef __ANDROID__
	if (application::get_hmd_traits().usb_net)
		list.push_back({
		        .id = "##usbnet",
		        .label = _C("setting name", "USB networking"),
		        .description = _("Enables connection by USB without ADB or developer mode.\nMake sure the server allows IPv6 link-local only connections."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.usb_network; },
		        .set_bool = [&config](bool v) { config.usb_network = v;config.save(); application::instance().set_usb_networking(v); },
		        .default_bool = default_config.usb_network,
		});
#endif

	list.push_back({
	        .id = "##extended",
	        .label = _C("setting name", "Extended configuration"),
	        .description = _("Allows unsafe configuration values, use at your own risk."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config] { return config.extended_config; },
	        .set_bool = [&config](bool v) { config.extended_config = v; config.save(); },
	        .default_bool = default_config.extended_config,
	});

	if (ctx.instance.has_extension(XR_EXT_PERFORMANCE_SETTINGS_EXTENSION_NAME))
	{
		list.push_back({
		        .id = "##high_power",
		        .label = _("High power mode"),
		        .description = _("Increase power usage to allow higher resolution and refresh rate. Drains battery and runs hot."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.high_power_mode; },
		        .set_bool = [&config](bool v) { config.high_power_mode = v; config.save(); },
		        .default_bool = default_config.high_power_mode,
		});
	}

	if (ctx.session.boundary_visibility_supported())
	{
		list.push_back({
		        .id = "##passthrough_boundary",
		        .label = _C("setting name", "Enable boundary in passthrough"),
		        .description = _("Shows the boundary while passthrough is on. Disable to walk freely outside of it. The boundary is always shown in VR."),
		        .ui = ui_kind::toggle,
		        .get_bool = [&config] { return config.passthrough_boundary_enabled; },
		        .set_bool = [&ctx, &config](bool v) { config.passthrough_boundary_enabled = v; config.save(); ctx.session.set_passthrough_boundary_enabled(v); },
		        .default_bool = default_config.passthrough_boundary_enabled,
		});
	}

	bool disable_instream_gui = false;
	bool disable_instream_gui_popup_open = ImGui::IsPopupOpen("confirm disable in stream gui");
	list.push_back({
	        .id = "##stream_gui",
	        .label = _C("setting name", "In-stream window"),
	        .description = _("Enables the configuration window to be shown while the game is streaming. If enabled, the window is activated by pressing both thumbsticks."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config, &disable_instream_gui_popup_open] { return config.enable_stream_gui and not disable_instream_gui_popup_open; },
	        .set_bool = [&ctx, &config, &disable_instream_gui](bool v) {
			if (ctx.in_game and not v)
			{
				disable_instream_gui = true;
			}
			else
			{
				config.enable_stream_gui = v;
				config.save();
			} },
	        .default_bool = default_config.enable_stream_gui,
	});

	ui::page_header(_cS("page header title", "System"), _cS("page header suibtitle", "Language and advanced options."));
	render_settings(ctx, "##system", list);

	if (disable_instream_gui)
		ImGui::OpenPopup("confirm disable in stream gui");
}

void settings_passthrough_box(const settings_context & ctx)
{
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;
	auto & set = config.boxes;
	named_box * const box = set.current();
	std::vector<setting> list;
	const std::string mark_first = _("Mark a box first.");
	const auto marked = [box] { return box != nullptr; };
	const auto names = [](const auto & things) {
		std::vector<std::string> res;
		for (const auto & x: things)
			res.push_back(x.name);
		return res;
	};
	// Asked twice, there is no way back
	static double remove_pressed = -10;
	static int remove_what = 0;
	const auto remove = [](int what, const std::string & label, std::function<void()> action) {
		const bool sure = remove_what == what and ImGui::GetTime() - remove_pressed < 4;
		return std::pair{sure ? _("Press again to remove") : label, std::function<void()>([=] {
			                 remove_what = what;
			                 remove_pressed = sure ? -10 : ImGui::GetTime();
			                 if (sure)
				                 action();
		                 })};
	};

	list.push_back({
	        .id = "##box_enabled",
	        .label = _("Show the boxes"),
	        .description = _("Shows the real room inside boxes around your piano, desk or other things. Uses some headset power while enabled."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config, box] { return config.box_enabled and box; },
	        .set_bool = [&config](bool v) { config.box_enabled = v; config.save(); },
	        .enabled = marked,
	        .disabled_tooltip = mark_first,
	});

	const auto status = pc_recorder_status();
	list.push_back({
	        .id = "##box_find",
	        .label = _("Find my room"),
	        .description = _("Moves the boxes back when they are in the wrong place. Look around until the controllers buzz. Needs a saved room and the recorder on the PC."),
	        .ui = ui_kind::button,
	        .button_label = _("Find"),
	        .on_click = [&ctx] { ctx.start_scan_recording(true); },
	        .enabled = [&status] { return status.has_value(); },
	        .disabled_tooltip = _("The recorder on the PC is not running."),
	});
	list.push_back({
	        .id = "##box_find_auto",
	        .label = _("Find my room automatically"),
	        .description = _("Looks for the saved room once when the first stream starts, and tells you when it may have moved later on."),
	        .ui = ui_kind::toggle,
	        .get_bool = [&config] { return config.find_room_auto; },
	        .set_bool = [&config](bool v) { config.find_room_auto = v; config.save(); },
	        .default_bool = default_config.find_room_auto,
	});

	// Layouts
	const bool layouts_full = set.layouts.size() >= box_set::max_layouts;
	set.layout(); // there is always one
	list.push_back({
	        .id = "##box_layout",
	        .label = _("Layout"),
	        .description = _("A set of boxes. Only the boxes of the chosen one are shown."),
	        .ui = ui_kind::combo,
	        .get_int = [&set] { return int(set.active); },
	        .set_int = [&config, &set](int v) { set.active = v; set.selected = 0; config.save(); },
	        .options = [&] { return names(set.layouts); },
	        .title = _("Layout"),
	});
	list.push_back({
	        .id = "##box_layout_add",
	        .label = _("New layout"),
	        .description = _("Starts as a copy of this one."),
	        .ui = ui_kind::button,
	        .button_label = _("Copy to a new layout"),
	        .on_click = [&config, &set] { set.add_layout(); config.save(); },
	        .enabled = [layouts_full] { return not layouts_full; },
	        .disabled_tooltip = fmt::format(_F("At most {} layouts."), box_set::max_layouts),
	});
	if (set.layouts.size() > 1)
	{
		auto [label, action] = remove(1, _("Remove this layout"), [&config, &set] { set.remove_layout(); config.save(); });
		list.push_back({
		        .id = "##box_layout_remove",
		        .label = _("Remove layout"),
		        .description = _("Also removes the boxes in it. Other layouts keep theirs."),
		        .ui = ui_kind::button,
		        .button_label = label,
		        .on_click = action,
		});
	}
	const bool full = set.boxes().size() >= box_set::max_boxes;
	if (ctx.edit_room)
		list.push_back({
		        .id = "##box_edit",
		        .label = _("Edit in the room"),
		        .description = _("Point at a box to change it: move it, or drag its sides."),
		        .ui = ui_kind::button,
		        .button_label = _("Edit by pointing"),
		        .on_click = ctx.edit_room,
		});
	list.push_back({
	        .id = "##box_add",
	        .label = _("New box"),
	        .description = _("Touch three corners of something with the right controller."),
	        .ui = ui_kind::button,
	        .button_label = _("Mark a new box"),
	        .on_click = [&ctx] { ctx.enter_box_marking(true); },
	        .enabled = [full] { return not full; },
	        .disabled_tooltip = fmt::format(_F("At most {} boxes in a layout."), box_set::max_boxes),
	});

	if (ctx.add_shared_boxes and status)
		list.push_back({
		        .id = "##box_shared",
		        .label = _("Boxes from the PC"),
		        .description = _("Adds the rectangles that were named on the PC, such as monitors. Boxes with the same name stay as they are."),
		        .ui = ui_kind::button,
		        .button_label = _("Add"),
		        .on_click = ctx.add_shared_boxes,
		        .enabled = [&set, full] { return set.place_valid and not full; },
		        .disabled_tooltip = full ? fmt::format(_F("At most {} boxes in a layout."), box_set::max_boxes) : _("Use Find my room first."),
		});

	ui::page_header(_("Passthrough boxes"), _("See your real piano, desk or other things while in VR."));
	render_settings(ctx, "##passthrough_box", list);
	// A layout or box may be gone now: show the rest from the next frame on
	if (not box or set.current() != box)
		return;
	list.clear();

	list.push_back({
	        .id = "##box_select",
	        .label = _("Box"),
	        .description = _("The box to change. It has green edges while this page is open."),
	        .ui = ui_kind::combo,
	        .get_int = [&set] { return int(set.selected); },
	        .set_int = [&set](int v) { set.selected = v; },
	        .options = [&] { return names(set.boxes()); },
	        .title = _("Box"),
	});
	const std::vector<std::string> common{_("Piano"), _("Desk"), _("Table"), _("Keyboard"), _("Monitor"), _("Couch"), _("Chair"), _("Shelf"), _("Door"), _("Window"), _("Drink"), _("Box")};
	std::vector<std::string> choices{box->name};
	for (const auto & name: common)
		if (auto n = set.free_name(name, box); n != box->name)
			choices.push_back(n);
	list.push_back({
	        .id = "##box_name",
	        .label = _("Name"),
	        .ui = ui_kind::combo,
	        .get_int = [] { return 0; },
	        .set_int = [&config, box, &choices](int v) { box->name = choices[v]; config.save(); },
	        .options = [&choices] { return choices; },
	        .title = _("Name"),
	});
	list.push_back({
	        .id = "##box_on",
	        .label = _("Show this box"),
	        .ui = ui_kind::toggle,
	        .get_bool = [box] { return box->enabled; },
	        .set_bool = [&config, box](bool v) { box->enabled = v; config.save(); },
	});
	add_shown_from(list, box->from, config.guard.options.show, [] {}, [&config] { config.save(); });
	list.push_back({
	        .id = "##box_one_sided",
	        .label = _("Only from the front"),
	        .description = _("Hides the box while you are behind it. The front is the edge you marked first."),
	        .ui = ui_kind::toggle,
	        .get_bool = [box] { return box->one_sided; },
	        .set_bool = [&config, box](bool v) { box->one_sided = v; config.save(); },
	});
	list.push_back({
	        .id = "##box_mark",
	        .label = _("Position"),
	        .description = _("Touch three corners with the right controller. Do it again if the box is no longer in the right place."),
	        .ui = ui_kind::button,
	        .button_label = _("Mark it again"),
	        .on_click = [&ctx] { ctx.enter_box_marking(false); },
	});

	const auto margin = [&](const char * id, std::string label, std::string description, float passthrough_box::* member, int min, int max) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::slider,
		        .get_int = [box, member] { return int(std::lround(box->box.*member * 100)); },
		        .set_int = [&config, box, member](int v) { box->box.*member = v / 100.f; config.save(); },
		        .v_min = min,
		        .v_max = max,
		        .fmt = "%d cm",
		        .default_int = int(std::lround(passthrough_box{}.*member * 100)),
		});
	};
	margin("##box_above", _("Space above"), _("Make room for your hands."), &passthrough_box::above, 0, 100);
	margin("##box_front", _("Space in front"), _("Towards you, for your wrists."), &passthrough_box::front, 0, 60);
	margin("##box_sides", _("Space on the sides"), _("Added on the left and on the right."), &passthrough_box::sides, 0, 50);
	margin("##box_below", _("Space below"), _("Below the marked corners."), &passthrough_box::below, 0, 100);

	// Last: it invalidates the box
	auto [label, action] = remove(2, _("Remove this box"), [&config, &set] { set.remove_current(); config.save(); });
	list.push_back({
	        .id = "##box_remove",
	        .label = _("Remove box"),
	        .ui = ui_kind::button,
	        .button_label = label,
	        .on_click = action,
	});
	ui::page_header(box->name, "");
	render_settings(ctx, "##passthrough_box_one", list);
}

void settings_boundaries(const settings_context & ctx, const guard_context & room)
{
	auto & config = ctx.config;
	auto & set = config.guard;
	auto & o = set.options;
	const room_guard::settings standard = ctx.default_config.guard.options;
	std::vector<setting> list;
	const bool shown = room.place_known and room.trusted;
	const std::string find_first = _("Use Find my room first.");
	const auto recorder = pc_recorder_status();

	const std::string pieces = room.plan ? fmt::format(_F("Floor plan loaded: {} dots, {} lines."), room.plan->dots.size(), room.plan->lines.size()) : room.loading ? _("Loading the floor plan from the PC...") : _("No floor plan from the PC yet: no dots and no outline.");
	list.push_back({
	        .id = "##guard_place",
	        .label = shown ? _("Your room is in place") : _("Warnings are hidden"),
	        .description = shown ? pieces : room.place_known ? _("The headset may have moved its coordinates. Look at the outlines: if they are still in the right place, say so. Otherwise find your room again.") : _("The place of your room is not known."),
	        .ui = ui_kind::button,
	        .button_label = _("Find my room"),
	        .on_click = room.find,
	        .enabled = [&recorder] { return recorder.has_value(); },
	        .disabled_tooltip = _("The recorder on the PC is not running."),
	});
	if (room.place_known and not room.trusted)
		list.push_back({
		        .id = "##guard_confirm",
		        .label = _("Still in the right place"),
		        .ui = ui_kind::button,
		        .button_label = _("It is right"),
		        .on_click = room.confirm,
		});

	const auto toggle = [&](const char * id, std::string label, std::string description, bool room_guard::settings::* member) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::toggle,
		        .get_bool = [&o, member] { return o.*member; },
		        .set_bool = [&config, &o, member](bool v) { o.*member = v; config.save(); },
		        .default_bool = standard.*member,
		});
	};
	toggle("##guard_dots", _("Warning dots"), _("Red circles on real things from your room scan, when you or your hands come near."), &room_guard::settings::dots);
	toggle("##guard_boundaries", _("Boundaries"), _("Walls, boxes and edges that you placed. They appear when you come near."), &room_guard::settings::boundaries);
	toggle("##guard_outline", _("Room outline"), _("Faint lines on the floor around walls and furniture, to find your way."), &room_guard::settings::outline);

	const auto slider = [&](const char * id, std::string label, std::string description, float room_guard::settings::* member, float scale, int min, int max, const char * fmt) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::slider,
		        .get_int = [&o, member, scale] { return int(std::lround(o.*member * scale)); },
		        .set_int = [&config, &o, member, scale](int v) { o.*member = v / scale; config.save(); },
		        .v_min = min,
		        .v_max = max,
		        .fmt = fmt,
		        .default_int = int(std::lround(standard.*member * scale)),
		});
	};
	slider("##guard_show", _("Appears at"), _("Distance over the floor from your head or a hand. Height does not matter, so low things count too. Passthrough boxes use it as well. Each one can have its own."), &room_guard::settings::show, 100, 20, 200, "%d cm");
	slider("##guard_full", _("Full strength at"), "", &room_guard::settings::full, 100, 0, 150, "%d cm");
	slider("##guard_above", _("Reach upwards"), _("Things higher than this above a hand or your eyes don't count: a lamp warns only when you reach for it."), &room_guard::settings::above, 100, 0, 150, "%d cm");
	slider("##guard_dots_strength", _("Strength of the dots"), "", &room_guard::settings::dots_strength, 100, 10, 100, "%d%%");
	slider("##guard_boundaries_strength", _("Strength of the boundaries"), "", &room_guard::settings::boundaries_strength, 100, 10, 100, "%d%%");
	slider("##guard_outline_strength", _("Strength of the outline"), "", &room_guard::settings::outline_strength, 100, 5, 100, "%d%%");
	slider("##guard_outline_range", _("Range of the outline"), "", &room_guard::settings::outline_range, 10, 10, 100, "%d x 10 cm");

	ui::page_header(_("Room warnings"), _("A help for moving around, not a safety system: keep the boundary of the headset on.\nIt knows your room as it was recorded. Moved furniture, people and pets are not in it."));
	render_settings(ctx, "##boundaries", list);
	list.clear();

	const bool full = set.boundaries.size() >= room_guard::max_boundaries;
	const auto add = [&](const char * id, std::string label, std::string description, std::string button, room_guard::boundary::shape kind) {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::button,
		        .button_label = std::move(button),
		        .on_click = [&room, kind] { room.mark(kind); },
		        .enabled = [shown, full] { return shown and not full; },
		        .disabled_tooltip = full ? fmt::format(_F("At most {} boundaries."), room_guard::max_boundaries) : find_first,
		});
	};
	list.push_back({
	        .id = "##guard_edit",
	        .label = _("Edit in the room"),
	        .description = _("Point at a wall, box or edge to change it: move it, or drag its sides and corners."),
	        .ui = ui_kind::button,
	        .button_label = _("Edit by pointing"),
	        .on_click = room.edit,
	});
	using shape = room_guard::boundary::shape;
	add("##guard_wall", _("New walls"), _("Touch one corner after another: each one continues from the last."), _("Mark walls"), shape::wall);
	add("##guard_box", _("New box"), _("Touch two front corners and the back of a desk, shelf or bed."), _("Mark a solid box"), shape::box);
	add("##guard_edge", _("New edge"), _("Touch the two ends of a table edge, a step or a beam."), _("Mark an edge"), shape::edge);

	// Suggestions are only drawn on this page, and become boundaries one by one
	const auto names = [](const auto & things) {
		std::vector<std::string> res;
		for (const auto & x: things)
			res.push_back(x.name);
		return res;
	};
	toggle("##guard_suggestions", _("Suggested walls"), _("Shows walls and furniture that were found in your room scan, to add them with one press."), &room_guard::settings::suggestions);
	if (o.suggestions and shown and room.suggestions and not room.suggestions->empty())
	{
		auto & s = *room.suggestions;
		size_t & chosen = *room.suggestion;
		chosen = std::min(chosen, s.size() - 1);
		list.push_back({
		        .id = "##guard_suggestion",
		        .label = _("Suggestions from your scan"),
		        .description = _("Drawn in blue in the room while this page is open, the chosen one brighter. They do nothing until you add them."),
		        .ui = ui_kind::combo,
		        .get_int = [&chosen] { return int(chosen); },
		        .set_int = [&chosen](int v) { chosen = v; },
		        .options = [&] { return names(s); },
		        .title = _("Suggestions from your scan"),
		});
		list.push_back({
		        .id = "##guard_suggestion_add",
		        .label = _("Use this suggestion"),
		        .ui = ui_kind::button,
		        .button_label = _("Add it"),
		        .on_click = [&] {
			        passthrough_box box = s[chosen].box;
			        config.boxes.place.move(box);
			        if (set.add(s[chosen].name, s[chosen].kind, box, config.boxes))
			        {
				        o.boundaries = true;
				        s.erase(s.begin() + chosen);
				        config.save();
			        } },
		        .enabled = [full] { return not full; },
		});
		list.push_back({
		        .id = "##guard_suggestion_skip",
		        .label = _("Not this one"),
		        .ui = ui_kind::button,
		        .button_label = _("Skip it"),
		        .on_click = [&] { s.erase(s.begin() + chosen); },
		});
	}
	ui::page_header(_("Boundaries"), "");
	render_settings(ctx, "##boundaries_add", list);
	list.clear();

	auto * const b = set.current();
	if (not b)
		return;
	const bool here = set.here(*b, config.boxes);
	list.push_back({
	        .id = "##guard_select",
	        .label = _("Boundary"),
	        .description = here ? _("The one to change. It is green while this page is open.") : room.place_known ? _("This one belongs to another saved room and is not shown.") : "",
	        .ui = ui_kind::combo,
	        .get_int = [&set] { return int(set.selected); },
	        .set_int = [&set](int v) { set.selected = v; },
	        .options = [&] { return names(set.boundaries); },
	        .title = _("Boundary"),
	});
	std::vector<std::string> choices{b->name};
	for (const auto & name: {_("Wall"), _("Desk"), _("Table"), _("Shelf"), _("Cabinet"), _("Bed"), _("Couch"), _("Chair"), _("Piano"), _("Door"), _("Window"), _("Lamp"), _("Step"), _("Corner"), _("Box"), _("Edge")})
		if (auto n = set.free_name(name, b); n != b->name)
			choices.push_back(n);
	list.push_back({
	        .id = "##guard_name",
	        .label = _("Name"),
	        .ui = ui_kind::combo,
	        .get_int = [] { return 0; },
	        .set_int = [&config, b, &choices](int v) { b->name = choices[v]; config.save(); },
	        .options = [&choices] { return choices; },
	        .title = _("Name"),
	});
	list.push_back({
	        .id = "##guard_on",
	        .label = _("Use this boundary"),
	        .ui = ui_kind::toggle,
	        .get_bool = [b] { return b->enabled; },
	        .set_bool = [&config, b](bool v) { b->enabled = v; config.save(); },
	});
	add_shown_from(list, b->from, o.show, [] {}, [&config] { config.save(); });
	list.push_back({
	        .id = "##guard_move",
	        .label = _("Position"),
	        .ui = ui_kind::button,
	        .button_label = _("Move it by hand"),
	        .on_click = room.move,
	        .enabled = [here, shown] { return here and shown; },
	        .disabled_tooltip = find_first,
	});
	// Asked twice, and last: it invalidates b
	static double pressed = -10;
	const bool sure = ImGui::GetTime() - pressed < 4;
	list.push_back({
	        .id = "##guard_remove",
	        .label = _("Remove boundary"),
	        .ui = ui_kind::button,
	        .button_label = sure ? _("Press again to delete") : _("Delete this boundary"),
	        .on_click = [&config, &set, sure] {
		        pressed = sure ? -10 : ImGui::GetTime();
		        if (sure)
		        {
			        set.remove_current();
			        config.save();
		        } },
	});
	ui::page_header(b->name, "");
	render_settings(ctx, "##boundaries_one", list);
}

// The window next to the room while things are changed by pointing at them
void settings_room_editor(const settings_context & ctx, const edit_context & e)
{
	auto & config = ctx.config;
	std::vector<setting> list;
	const auto button = [&](const char * id, std::string label, std::string description, std::string text, std::function<void()> action, bool enabled = true, std::string why = "") {
		list.push_back({
		        .id = id,
		        .label = std::move(label),
		        .description = std::move(description),
		        .ui = ui_kind::button,
		        .button_label = std::move(text),
		        .on_click = std::move(action),
		        .enabled = [enabled] { return enabled; },
		        .disabled_tooltip = std::move(why),
		});
	};
	const auto save = [&config] { config.save(); };
	const auto thing = [&](auto * x, auto & owner, const std::vector<std::string> & common) {
		std::vector<std::string> choices{x->name};
		for (const auto & name: common)
			if (auto n = owner.free_name(name, x); n != x->name)
				choices.push_back(n);
		list.push_back({
		        .id = "##edit_name",
		        .label = _("Name"),
		        .ui = ui_kind::combo,
		        .get_int = [] { return 0; },
		        .set_int = [x, choices, &e, save](int v) { e.remember("name"); x->name = choices[v]; save(); },
		        .options = [choices] { return choices; },
		        .title = _("Name"),
		});
		add_shown_from(list, x->from, config.guard.options.show, [&e] { e.remember("shown"); }, save);
		list.push_back({
		        .id = "##edit_on",
		        .label = _("In use"),
		        .ui = ui_kind::toggle,
		        .get_bool = [x] { return x->enabled; },
		        .set_bool = [x, &e, save](bool v) { e.remember("enabled"); x->enabled = v; save(); },
		});
	};

	if (e.cutout)
	{
		ui::page_header(e.cutout->name, _("Shows the real room. Drag it with the trigger, or drag one of its dots."));
		thing(e.cutout, config.boxes, {_("Piano"), _("Desk"), _("Table"), _("Keyboard"), _("Monitor"), _("Couch"), _("Chair"), _("Shelf"), _("Door"), _("Window"), _("Drink"), _("Box")});
		list.push_back({
		        .id = "##edit_one_sided",
		        .label = _("Only from the front"),
		        .ui = ui_kind::toggle,
		        .get_bool = [&e] { return e.cutout->one_sided; },
		        .set_bool = [&e, save](bool v) { e.remember("one_sided"); e.cutout->one_sided = v; save(); },
		});
	}
	else if (e.boundary)
	{
		using shape = room_guard::boundary::shape;
		ui::page_header(e.boundary->name, e.boundary->kind == shape::box ? _("Warns you. Drag it with the trigger, or drag one of its dots.") : _("Warns you. Drag it with the trigger, or drag one of its ends."));
		thing(e.boundary, config.guard, {_("Wall"), _("Desk"), _("Table"), _("Shelf"), _("Cabinet"), _("Bed"), _("Couch"), _("Chair"), _("Piano"), _("Door"), _("Window"), _("Lamp"), _("Step"), _("Corner"), _("Box"), _("Edge")});
		if (e.boundary->kind == shape::wall)
			list.push_back({
			        .id = "##edit_corners",
			        .label = _("Keep corners together"),
			        .description = _("Walls that meet in a corner stay joined."),
			        .ui = ui_kind::toggle,
			        .get_bool = [&e] { return *e.keep_corners; },
			        .set_bool = [&e](bool v) { *e.keep_corners = v; },
			});
	}
	else
	{
		using shape = room_guard::boundary::shape;
		ui::page_header(_("Edit in the room"), _("Point at something and pull the trigger to choose it.\nThen drag it, or drag its dots. The stick turns it and moves it closer or away."));
		const std::string find_first = _("Use Find my room first.");
		if (not e.place_known and not config.guard.boundaries.empty())
			ImGui::TextWrapped("%s", _("Walls, solid boxes and edges are not shown: the place of your room is not known. Use Find my room, or say on the Room page that it is right.").c_str());
		button("##edit_wall", _("New walls"), _("Touch one corner after another."), _("Mark walls"), [&e] { e.mark(shape::wall); }, e.place_known, find_first);
		button("##edit_box", _("New box"), _("Warns you about a desk, shelf or bed."), _("Mark a solid box"), [&e] { e.mark(shape::box); }, e.place_known, find_first);
		button("##edit_edge", _("New edge"), _("A table edge, a step or a beam."), _("Mark an edge"), [&e] { e.mark(shape::edge); }, e.place_known, find_first);
		button("##edit_cutout", _("New passthrough box"), _("Shows the real thing."), _("Mark a new box"), e.mark_cutout, config.boxes.boxes().size() < box_set::max_boxes, fmt::format(_F("At most {} boxes in a layout."), box_set::max_boxes));
	}
	if (e.cutout or e.boundary)
		button("##edit_remove", _("Remove"), _("Undo brings it back."), _("Delete it"), e.remove);
	button("##edit_undo", _("Last change"), "", _("Undo"), e.undo, e.can_undo);
	button("##edit_done", _("Finished"), _("Or press B."), _("Done"), e.done);
	render_settings(ctx, "##room_editor", list);
}

// The recorder on the PC writes "<unix time> <text>" to a system property over adb every few seconds
std::optional<std::string> pc_recorder_status()
{
	const std::string value = pc_property("debug.roomscan");
	char * text = nullptr;
	const long long when = strtoll(value.c_str(), &text, 10);
	if (text != value.c_str() and *text == ' ' and std::abs((long long)time(nullptr) - when) < 20)
		return text + 1;
	return std::nullopt;
}

void settings_debug(const settings_context & ctx)
{
	auto & config = ctx.config;
	std::vector<setting> list;
	const auto status = pc_recorder_status();

	list.push_back({
	        .id = "##scan_record",
	        .label = "Record a room scan",
	        .description = "PC recorder: " + status.value_or("not running"),
	        .ui = ui_kind::button,
	        .button_label = "Record",
	        .on_click = [&ctx] { ctx.start_scan_recording(false); },
	        .enabled = [&status] { return status.has_value(); },
	        .disabled_tooltip = "Start it on the PC: systemctl --user start room-scan-recorder",
	});
	list.push_back({
	        .id = "##scan_find",
	        .label = "Find my room",
	        .description = "Look around until the controllers buzz, usually a few seconds. The piano box then moves to where the piano really is.",
	        .ui = ui_kind::button,
	        .button_label = "Find",
	        .on_click = [&ctx] { ctx.start_scan_recording(true); },
	        .enabled = [&status] { return status.has_value(); },
	});
	list.push_back({
	        .id = "##scan_view",
	        .label = "Show the saved room",
	        .description = "Draws the saved room as dots over the real one, after Find my room. You can move it by hand if it does not line up; the box moves with it.",
	        .ui = ui_kind::button,
	        .button_label = "Show",
	        .on_click = ctx.show_room,
	        .enabled = [&status] { return status.has_value(); },
	});
	list.push_back({
	        .id = "##scan_tune",
	        .label = "Fine-tune the box",
	        .description = "Move the box by hand. Every change is written down, to find patterns in the error.",
	        .ui = ui_kind::button,
	        .button_label = "Fine-tune",
	        .on_click = ctx.fine_tune,
	        .enabled = [&config] { return config.boxes.current() != nullptr; },
	        .disabled_tooltip = "Mark a box first.",
	});
	list.push_back({
	        .id = "##scan_points",
	        .label = "Check points",
	        .description = "Touch the same corners after every Find my room. Choose the number with the right stick. Saved points are drawn in the room with their number, and it shows how far you are from the first time.",
	        .ui = ui_kind::button,
	        .button_label = "Touch points",
	        .on_click = ctx.check_points,
	        .enabled = [&status] { return status.has_value(); },
	});
	list.push_back({
	        .id = "##scan_save",
	        .label = "Save as my room",
	        .description = "Uses the last recording and the piano box as they are now. Mark the piano first, without restarting the app in between.",
	        .ui = ui_kind::button,
	        .button_label = "Save",
	        .on_click = ctx.save_scanned_room,
	        .enabled = [&status, &config] { return status.has_value() and config.boxes.piano(); },
	        .disabled_tooltip = "Needs the PC recorder and a marked piano.",
	});
	list.push_back({
	        .id = "##scan_rate",
	        .label = "Frames per second",
	        .description = "How many pictures a recording measures. The cameras give 30, more than 10 rarely helps.",
	        .ui = ui_kind::segmented,
	        .get_int = [&config] { return std::clamp(int(config.scan_rate) / 5 - 1, 0, 2); },
	        .set_int = [&config](int v) { config.scan_rate = (v + 1) * 5; config.save(); },
	        .options = [] { return std::vector<std::string>{"5", "10", "15"}; },
	        .default_int = int(ctx.default_config.scan_rate) / 5 - 1,
	});
	list.push_back({
	        .id = "##scan_size",
	        .label = "Resolution",
	        .description = "Size of the pictures for the surfaces, per side. 1/4 is sharper, but the paint appears more slowly.",
	        .ui = ui_kind::segmented,
	        .get_int = [&config] { return config.scan_size <= 4 ? 0 : 1; },
	        .set_int = [&config](int v) { config.scan_size = v == 0 ? 4 : 8; config.save(); },
	        .options = [] { return std::vector<std::string>{"1/4", "1/8"}; },
	        .default_int = 1,
	});

	ui::page_header("Debug", "Tools for testing. Recording: surfaces turn blue as they are measured, brighter is better. It only stops when you press A.");
	render_settings(ctx, "##debug", list);
}

void settings_theme(const settings_context & ctx)
{
	ui::theme & theme = ui::current();
	auto & config = ctx.config;
	auto & default_config = ctx.default_config;

	ui::page_header(_cS("page header title", "Theme"), _cS("page header subtitle", "Accent color, palette and sizing of the interface."));

	ImGui::PushStyleVar(ImGuiStyleVar_ItemSpacing, ui::metrics::card_item_spacing);
	const float control_w = ui::metrics::setting_control_width;

	ui::begin_card("##theme");
	{
		// Accent
		ImGui::TextUnformatted(_cS("setting name", "Accent color"));
		ImGui::Dummy({0, 2});
		for (const auto & swatch: ui::accent_swatches())
		{
			const bool selected = theme.accent.x == swatch.base.x and theme.accent.y == swatch.base.y and theme.accent.z == swatch.base.z;
			const auto flags = ImGuiColorEditFlags_NoTooltip | ImGuiColorEditFlags_NoBorder | (selected ? 0 : ImGuiColorEditFlags_NoDragDrop);
			if (ImGui::ColorButton(swatch.name, swatch.base, flags, {ImGui::GetFrameHeight() * 1.4f, ImGui::GetFrameHeight() * 1.4f}))
			{
				ui::set_accent(swatch);
				config.theme_accent = swatch.name;
				config.save();
			}
			ImGui::SameLine();
		}
		ImGui::NewLine();

		ui::row_separator();

		// Preset
		const auto preset_list = ui::presets();
		std::vector<ui::combo_item> preset_items;
		for (const auto & p: preset_list)
			preset_items.push_back({p.localized_name.c_str()});

		// seed the selection from the saved preset so the box matches what is applied
		auto f = [&](const configuration & cfg) {
			for (int i = 0; i < int(preset_list.size()); ++i)
				if (preset_list[i].name == cfg.theme_preset)
					return i;
			return 1; // dark_default
		};
		static int preset = f(config);
		static const int preset_default = f(default_config);

		ui::setting_label(_cS("setting name", "Preset"), _cS("setting description", "Surface and background palette"), control_w);
		if (ui::combo("##preset", _("Theme preset"), preset_items, &preset, control_w, &preset_default))
		{
			// keep the accent across a preset change, only the surfaces swap
			const ImVec4 keep_accent = theme.accent;
			const ImVec4 keep_hover = theme.accent_hovered;
			const ImVec4 keep_active = theme.accent_active;
			ui::set_theme(preset_list[preset]);
			theme.accent = keep_accent;
			theme.accent_hovered = keep_hover;
			theme.accent_active = keep_active;
			config.theme_preset = preset_list[preset].name;
			config.save();
		}

		ui::row_separator();

		// Rounding
		static const int rounding_default = default_config.theme_rounding;
		int rounding = int(theme.rounding);
		ui::setting_label(_cS("setting label", "Rounding"), _cS("setting description", "Corner radius of controls"), control_w);
		if (ui::slider_int("##rounding", &rounding, 0, 20, "%d px", {control_w, 0}, &rounding_default))
		{
			theme.rounding = float(rounding);
			config.theme_rounding = theme.rounding;
			config.save();
		}

		ui::row_separator();

		static const int card_rounding_default = 14;
		int card_rounding = int(theme.card_rounding);
		ui::setting_label(_cS("setting label", "Card rounding"), _cS("setting description", "Corner radius of panels"), control_w);
		if (ui::slider_int("##card_rounding", &card_rounding, 0, 28, "%d px", {control_w, 0}, &card_rounding_default))
		{
			theme.card_rounding = float(card_rounding);
			config.theme_card_rounding = theme.card_rounding;
			config.save();
		}

		ui::row_separator();

		// global font scale, 100% is the design default
		static const int font_scale_default = 100;
		int font_scale = int(theme.font_scale * 100);
		ui::setting_label(_cS("setting name", "Text size"), _cS("setting description", "Global font scale"), control_w);
		if (ui::slider_int("##font_scale", &font_scale, 60, 140, "%d%%", {control_w, 0}, &font_scale_default))
		{
			theme.font_scale = float(font_scale) / 100.f;
			config.theme_font_scale = theme.font_scale;
			config.save();
		}

		ui::row_separator();

		// Panel transparency, independent of the selected preset
		static const int opacity_default = int(default_config.theme_background_alpha * 100 + 0.5);
		int opacity = int(ui::background_alpha() * 100 + 0.5);
		ui::setting_label(_cS("setting name", "Panel opacity"), _cS("setting description", "Opacity of the panel and card backgrounds"), control_w);
		if (ui::slider_int("##opacity", &opacity, 20, 100, "%d%%", {control_w, 0}, &opacity_default))
		{
			ui::background_alpha() = float(opacity) / 100.f;
			config.theme_background_alpha = ui::background_alpha();
			config.save();
		}

		ui::end_card();
	}

	ImGui::PopStyleVar(); // ImGuiStyleVar_ItemSpacing
}

} // namespace wivrn::gui
