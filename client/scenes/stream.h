/*
 * WiVRn VR streaming
 * Copyright (C) 2022  Guillaume Meunier <guillaume.meunier@centraliens.net>
 * Copyright (C) 2022  Patrick Nicolas <patricknicolas@laposte.net>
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

#include "app_launcher.h"
#include "application.h"
#include "audio/audio.h"
#include "configuration.h"
#include "decoder/shard_accumulator.h"
#include "foveation.h"
#include "guard_view.h"
#include "gui_settings.h"
#include "render/imgui_impl.h"
#include "room_edit.h"
#include "scene.h"
#include "scenes/input_profile.h"
#include "scan_paint.h"
#include "stream_defoveator.h"
#include "utils/thread_safe.h"
#include "wifi_lock.h"
#include "wivrn_client.h"
#include "wivrn_packets.h"
#include "xr/space.h"
#include <functional>
#include <map>
#include <mutex>
#include <optional>
#include <queue>
#include <shared_mutex>
#include <thread>
#include <vulkan/vulkan_core.h>

namespace scenes
{
class stream : public scene_impl<stream>, public std::enable_shared_from_this<stream>
{
public:
	enum class state
	{
		initializing,
		streaming,
		stalled,
		shutdown,
	};
	static const size_t image_buffer_size = 3;

	app_launcher apps;

private:
	static const size_t view_count = 2;
	static const size_t decoder_count = view_count + 1;

	struct accumulator_images
	{
		std::unique_ptr<wivrn::shard_accumulator> decoder;
		// latest frames, rolling buffer
		std::array<std::shared_ptr<wivrn::shard_accumulator::blit_handle>, image_buffer_size> latest_frames;

		std::shared_ptr<wivrn::shard_accumulator::blit_handle> frame(uint64_t id) const;
		bool empty() const;
	};

	wifi_lock::wifi wifi;

	// for frames inside accumulator images
	std::mutex frames_mutex;
	std::array<std::shared_ptr<wivrn::shard_accumulator::blit_handle>, decoder_count> common_frame(XrTime display_time);

	std::unique_ptr<wivrn_session> network_session;
	std::thread network_thread;
	thread_safe<to_headset::tracking_control> tracking_control{};
	std::array<std::atomic<interaction_profile>, 3> interaction_profiles; // left hand, right hand, gamepad
	std::atomic<bool> gamepad_mode = false;

	struct chord_state
	{
		XrAction a = XR_NULL_HANDLE;
		XrAction b = XR_NULL_HANDLE;
		uint32_t clicks_needed = 1;

		bool both_released = false;
		uint32_t clicks_done = 0;
		XrTime first_click_time = 0;

		void reset()
		{
			both_released = false;
			clicks_done = 0;
			first_click_time = 0;
		}

		// Read actions a and b and determine if they were activated together clicks_needed times in a row
		bool check(XrTime now);
	};
	chord_state menu_chord = {};
	chord_state gamepad_chord = {.clicks_needed = 2};

	bool using_frame_gamepad() const
	{
		return gamepad_mode.load() and
		       interaction_profiles[0].load() == interaction_profile::valve_frame_controller_valve and
		       interaction_profiles[1].load() == interaction_profile::valve_frame_controller_valve;
	}
	std::atomic<bool> interaction_profile_changed = false;
	std::atomic<XrTime> scheduled_derived_pose = 0; // Tracking thread will compute derived pose when time is reached
	std::atomic<bool> recenter_requested = false;
	std::atomic<bool> hid_forwarding = false;
	std::atomic<XrDuration> display_time_phase = 0;
	std::atomic<XrDuration> display_time_period = 0;
	XrTime last_display_time = 0;
	std::atomic<XrDuration> real_display_period = 0;
	std::optional<std::thread> tracking_thread;

	std::shared_mutex decoder_mutex;
	std::optional<to_headset::video_stream_description> video_stream_description;
	std::array<accumulator_images, decoder_count> decoders; // Locked by decoder_mutex

	std::optional<stream_defoveator> defoveator;

	vk::raii::Fence fence = nullptr;
	vk::raii::CommandBuffer command_buffer = nullptr;

	struct haptics_action
	{
		XrAction action;
		XrPath path;
		float amplitude;
	};
	std::unordered_multimap<device_id, haptics_action> haptics_actions;
	std::vector<std::tuple<device_id, XrAction, XrActionType>> input_actions;

	std::atomic<state> state_ = state::initializing;

	void set_state(state new_state)
	{
		state prev = state_;
		if (prev == state::shutdown)
			return;

		state_.compare_exchange_strong(prev, new_state);
	}

	client_foveation::center foveation_center;
	xr::swapchain swapchain;

	std::optional<audio> audio_handle;

	std::optional<xr::hand_tracker> left_hand;
	std::optional<xr::hand_tracker> right_hand;
	std::optional<input_profile> input;
	static inline const uint32_t layer_controllers = 1 << 0;
	static inline const uint32_t layer_rays = 1 << 1;

	// Size of the composition layer used for the controllers
	uint32_t width;
	uint32_t height;

	std::optional<imgui_context> imgui_ctx;
	ImTextureID wivrn_logo = 0; // wordmark logo shown in the top bar, like the lobby
	struct gui_toast
	{
		std::string content;
		bool is_urgent = false;
	};

	static bool is_interactable(stream_tab);
	bool is_gui_interactable() const;

	// settings sub-page, client-only: the wire stream_tab stays settings
	enum class settings_page
	{
		video,
		audio,
		streaming,
		post_processing,
		devices,
		tracking,
		theme,
		system,
		room,
		debug,
	};
	settings_page current_settings_page = settings_page::video;

	// Marking the corners of the passthrough box. Uses stream_tab::foveation_settings as gui status because
	// the tab list is shared with the server
	struct box_marking
	{
		enum class step
		{
			front_first,
			front_second,
			back,
			adjust,
		};
		step current = step::front_first;
		std::array<glm::vec3, 3> points{};
		::passthrough_box box;
		::passthrough_box margins = box;
		bool add = false; // a new box, otherwise the selected one gets a new place
		// Buttons held when entering a step are ignored until they are released
		bool ok_held = true;
		bool cancel_held = true;
	};
	std::optional<box_marking> marking;

	// Recording of passthrough and head tracking for a room scan. Also uses stream_tab::foveation_settings.
	// The PC follows the "scanrec" lines in the log and records the screen
	struct scan_recording
	{
		XrTime begin = 0; // set on the first frame, after the countdown
		XrTime end = 0;
		bool started = false;
		bool cancel_held = true;
		bool ok_held = true;
		bool find = false; // short recording, to find the saved room
		int match = 0; // how far off the room may be, in mm, from the PC while it is looking. 0: nothing heard, -1: not recognised yet
		XrTime match_time = 0; // last look at it
		bool good = false; // it was good enough once, the user knows
		XrTime taking = 0; // the user is happy with it, or the time is over: waiting for the final answer
		bool automatic = false; // started without the user asking
		bool add = false; // becomes a part of the saved room
		bool jumped = false; // the headset moved its coordinates during the recording
		uint32_t stage_changes = 0;
		stream_tab back = stream_tab::settings; // where to go afterwards
		bool fov_logged = false;
		bool painting = false;
		bool warned = false; // that the time is nearly over
		uint32_t frame = 0; // drawn in the picture, so the PC knows which head position belongs to it
	};
	std::optional<scan_recording> scan;
	std::optional<scan_paint> paint;
	// Identifies the last "Find my room": the PC answers with this number and the position of the box
	int64_t pending_room = 0;
	int64_t pending_save = 0; // the same for "Save as my room"
	void check_saved_room();
	// Boxes shared with other programs on the PC, through its room service
	std::string shared_boxes, shared_zones; // what the PC was told last
	XrTime shared_time = 0;
	int64_t pending_things = 0; // waiting for its rectangles
	void share_boxes(XrTime now);
	uint32_t pending_stage = 0; // stage_changes at that time: an answer in older coordinates is worthless

	// Tools that use the right controller while the room is visible. Also use stream_tab::foveation_settings
	struct room_tool
	{
		enum class kind
		{
			box, // move the box
			points, // touch check points
			room, // show the saved room, and move it together with the box
		};
		kind what = kind::box;
		bool painting = false;
		// kind::room
		scan_paint::offset moved;
		std::vector<room_edit::touch> touched; // corners, map: in our coordinates before the room was moved
		std::vector<std::pair<scan_paint::offset, std::vector<room_edit::touch>>> before; // for undo
		std::optional<glm::vec3> corner; // the one next to the controller, like touched
		::passthrough_box start; // the box before
		uint32_t stage_changes = 0;
		bool trigger_held = true, stick_held = true, holding = false;
		std::optional<XrTime> cancel_since;
		int point = 1;
		int confirm = 0; // this point was touched far from its saved place: ask once
		std::string message;
		float scroll = 0;
		::passthrough_box box;
		bool ok_held = true;
		bool cancel_held = true;
		std::optional<std::pair<glm::vec3, glm::quat>> grab; // last controller position while A is held
	};
	std::optional<room_tool> tool;
	// Warnings about the real room, in stream_guard.cpp
	struct boundary_tool
	{
		room_guard::boundary::shape kind{};
		bool moving = false; // the selected one, otherwise a new one is marked
		std::vector<glm::vec3> points;
		::passthrough_box box;
		// Buttons held at the start are ignored until they are released
		bool ok_held = true;
		bool ok_new = true;
		bool cancel_held = true;
		std::optional<std::pair<glm::vec3, glm::quat>> grab;
		// Walls are marked in a row, each from the last corner to the next. points: all corners so far
		float top = 2, bottom = 0; // metres above the floor that the user stood on
		std::vector<float> floors; // that floor for each corner, above the recorded one
		std::optional<XrTime> cancel_since; // B went down: a short press ends the row, a long one takes the last corner back
		bool full = false;
	};
	std::optional<boundary_tool> guard_tool;
	// Boxes, walls and edges are changed by pointing at them, in stream_edit.cpp. Also uses stream_tab::foveation_settings,
	// with a small window that can be used at the same time
	struct room_editor
	{
		struct thing
		{
			bool cutout = false; // a passthrough box, otherwise a boundary
			size_t index = 0;
			bool operator==(const thing &) const = default;
		};
		struct snapshot
		{
			std::vector<room_guard::boundary> boundaries;
			std::vector<box_layout> layouts;
			size_t active;
		};
		std::optional<thing> selected, pointed;
		room_edit::handle over = room_edit::handle::none; // of the selected thing
		float reach = 0; // to what the controller points at
		room_edit::ray ray;
		std::optional<room_edit::drag> drag;
		// Ends of other walls that move along with the left and the right one
		struct joint
		{
			size_t boundary;
			bool left, with_left;
		};
		std::vector<joint> joints;
		std::vector<::passthrough_box> joint_start;
		bool keep_corners = true;

		std::vector<snapshot> before; // for undo, the last one at the end
		std::string last_change;
		double last_change_time = 0;
		uint32_t stage_changes = 0;

		// Buttons held at the start are ignored until they are released
		bool trigger_held = true;
		bool grab_held = true; // the grip
		float floor = 0; // height of the recorded floor
		std::optional<bool> held_by_grip; // while something is dragged
		bool cancel_held = true;
		bool on_window = false;
		bool placed = false; // the window
		glm::vec3 menu_position{0}; // where the menu was before
		glm::quat menu_orientation{1, 0, 0, 0};
	};
	std::optional<room_editor> editor;
	bool back_to_editor = false; // when marking something new is finished
	static int find_room_match();
	void open_editor();
	void adjust_room(XrTime now, float period, std::optional<std::pair<glm::vec3, glm::quat>> aim, std::optional<glm::vec3> tip);
	std::vector<glm::vec3> room_corners() const;
	std::vector<room_guard::mark> adjust_marks() const;
	bool add_zone(); // a zone for screens, around the user
	void close_editor();
	bool update_editor(XrTime now, float period); // true if the controllers belong to the window
	std::vector<room_editor::thing> editor_things() const;
	::passthrough_box editor_box(const room_editor::thing & t) const; // in the coordinates of the headset
	void editor_put(const room_editor::thing & t, const ::passthrough_box & box);
	room_edit::shape editor_shape(const room_editor::thing & t) const;
	void editor_select(std::optional<room_editor::thing> t);
	void editor_align(const room_editor::thing & t, const room_edit::drag & d, ::passthrough_box & box, const std::vector<room_editor::thing> & things) const;
	void editor_remember(const std::string & what);
	void editor_undo();
	std::vector<room_guard::mark> editor_marks() const; // in the coordinates of the room
	void gui_room_editor();
	wivrn::gui::settings_context make_settings_context();
	std::optional<guard_view> guard;
	guard_loader guard_pc;
	std::string plan_age; // of the saved room on the PC, it changes when something is added to it
	XrTime plan_age_time = 0;
	std::string guard_shown; // room of the floor plan that guard has
	size_t guard_suggestion = 0;
	XrTime guard_time = 0, guard_begin = 0, box_time = 0;
	room_guard::body body_now(XrTime now) const; // in the coordinates of the headset
	bool room_trusted() const; // the headset has not moved its coordinates since the room was found
	bool guard_known = false; // place of the room, in the last frame
	bool guard_told = false; // the user knows that there are no warnings
	const room_guard::plan * floor_plan() const;
	void guard_room_found(int off = 0); // off: how far it may be off, in mm, 0: not known
	bool update_guard(XrTime now); // false if there is nothing to draw
	void draw_guard(uint32_t view, const std::array<XrPosef, view_count> & pose, const std::array<XrFovf, view_count> & fov, const std::array<XrPosef, view_count> & eyes);
	wivrn::gui::guard_context guard_settings();
	bool gui_wall_row(std::optional<glm::vec3> tip, bool ok, bool cancel, bool cancel_state, float floor, float top, float bottom, XrTime now, const std::function<::passthrough_box(glm::vec3, glm::vec3, float, float)> & wall);
	bool save_boundary(const char * name, room_guard::boundary::shape kind, const ::passthrough_box & box);
	void gui_boundary_tool(XrTime predicted_display_time, float predicted_display_period);

	// Where check points were touched, until the headset moves its coordinates
	std::map<int, glm::vec3> touched_points;
	uint32_t touched_stage = 0;
	std::vector<scan_paint::cell> point_marks();
	void gui_check_points(bool ok, std::optional<glm::vec3> tip);
	void close_tool();
	void gui_room_tool(XrTime predicted_display_time, float predicted_display_period);
	void log_box() const;
	void check_found_room();
	void cancel_scan();
	void start_scan(bool find, bool automatic, bool add = false);
	void update_auto_find(XrTime predicted_display_time);
	void show_toast(std::string text, bool longer = false);
	// Returns false when nothing must be drawn, to keep the picture clean
	bool update_scan(XrTime predicted_display_time);

	std::array<::passthrough_box::uniforms, view_count> get_box_uniforms(
	        std::array<XrPosef, view_count> & pose, // changed while scanning: the picture then follows the head
	        std::array<XrFovf, view_count> & fov,
	        XrTime display_time);
	void gui_box_marking(XrTime predicted_display_time, float predicted_display_period);

	// Tab currently being displayed
	stream_tab gui_status = stream_tab::hidden;
	// Tab that we will switch to if button is pressed
	stream_tab stored_gui_status = stream_tab::applications;
	// Tab that will be displayed on next render()
	std::atomic<stream_tab> next_gui_status = stream_tab::hidden;
	float dimming = 0;

	thread_safe<std::optional<gui_toast>> gui_toast;
	std::atomic<XrTime> gui_status_last_change;

	thread_safe<std::queue<std::string>> stream_error_queue;

	XrAction recenter_left = XR_NULL_HANDLE;
	XrAction recenter_right = XR_NULL_HANDLE;
	XrAction gui_distance_left = XR_NULL_HANDLE;
	XrAction gui_distance_right = XR_NULL_HANDLE;
	XrAction settings_adjust = XR_NULL_HANDLE;
	XrAction foveation_distance = XR_NULL_HANDLE;
	XrAction foveation_ok = XR_NULL_HANDLE;
	XrAction foveation_cancel = XR_NULL_HANDLE;

	// Position of the GUI relative to the view space, in view space axes, used when the GUI is not interactable
	glm::vec3 head_gui_position{-0.1, -0.3, -1.2}; // Shift 10cm left by default so that the stats are centered accounting for the tab list
	glm::quat head_gui_orientation{1, 0, 0, 0};

	// Position of the GUI relative to the world space, in world space axes, used when the GUI is interactable
	glm::vec3 world_gui_position;
	glm::quat world_gui_orientation;

	// Which controller is used for recentering and position of the GUI relative to the controller, in controller axes, during recentering
	std::optional<std::tuple<xr::spaces, glm::vec3, glm::quat>> recentering_context;
	void update_gui_position(xr::spaces controller, float predicted_display_period);

	// Keep a reference to the resources needed to blit the images until vkWaitForFences
	std::array<std::shared_ptr<wivrn::shard_accumulator::blit_handle>, decoder_count> current_blit_handles;

	XrTime running_application_req = 0;
	thread_safe<to_headset::running_applications> running_applications;

	stream(std::string server_name, scene & parent_scene);

	bool forward_hid_input(from_headset::hid::input_t, bool device_enabled);

public:
	~stream();

	static std::shared_ptr<stream> create(
	        std::unique_ptr<wivrn_session> session,
	        float guessed_fps,
	        std::string server_name,
	        scene & parent_scene);

	void render(const XrFrameState &) override;
	void on_focused() override;
	void on_unfocused() override;
	void on_xr_event(const xr::event &) override;
	void on_battery_update(battery::device device, const battery::battery_status &) override;

	bool on_input_key_down(uint8_t key_code) override;
	bool on_input_key_up(uint8_t key_code) override;
	bool on_input_mouse_move(float x, float y) override;
	bool on_input_button_down(uint8_t button) override;
	bool on_input_button_up(uint8_t button) override;
	bool on_input_scroll(float h, float v) override;

	void operator()(to_headset::crypto_handshake &&) {};
	void operator()(to_headset::pin_check_2 &&) {};
	void operator()(to_headset::pin_check_4 &&) {};
	void operator()(to_headset::handshake &&) {};
	void operator()(to_headset::server_message &&);
	void operator()(to_headset::video_stream_data_shard &&);
	void operator()(to_headset::haptics &&);
	void operator()(to_headset::timesync_query &&);
	void operator()(to_headset::tracking_control &&);
	void operator()(to_headset::feature_control &&);
	void operator()(to_headset::audio_stream_description &&);
	void operator()(to_headset::video_stream_description &&);
	void operator()(to_headset::refresh_rate_change &&);
	void operator()(to_headset::stream_tab_change &&);
	void operator()(to_headset::application_list &&);
	void operator()(to_headset::application_icon &&);
	void operator()(to_headset::running_applications &&);
	void operator()(audio_data &&);

	void push_blit_handle(wivrn::shard_accumulator * decoder, std::shared_ptr<wivrn::shard_accumulator::blit_handle> handle);

	void send_feedback(const wivrn::from_headset::feedback & feedback);

	state current_state() const
	{
		return state_;
	}

	// Whether the server mirrors forwarded input devices to uinput. The gamepad is also exposed
	// through OpenXR regardless, so this only affects forwarded keyboard and mouse.
	bool hid_forwarding_enabled() const
	{
		return hid_forwarding;
	}

	void exit();
	void start_application(std::string appid);

	static meta & get_meta_scene();
	std::optional<std::string> pop_stream_error();

private:
	void process_packets();
	void tracking();
	void read_actions();

	void on_interaction_profile_changed(const XrEventDataInteractionProfileChanged &);
	void send_derived_pose();

	void setup(const to_headset::video_stream_description &);
	void setup_reprojection_swapchain(uint32_t width, uint32_t height, bool foveation);
	void ensure_swapchain(bool cropped, uint32_t width, uint32_t height);

	vk::raii::QueryPool query_pool = nullptr;
	bool query_pool_filled = false;

	// Used for plots
	uint64_t bytes_received = 0;
	uint64_t bytes_sent = 0;
	float bandwidth_rx = 0;
	float bandwidth_tx = 0;

	struct gpu_timestamps
	{
		float gpu_time = 0;
	};

	struct global_metric
	{
		float gpu_time;
		float cpu_time = 0;
		float bandwidth_rx = 0;
		float bandwidth_tx = 0;
	};

	struct plot
	{
		std::string title;
		struct subplot
		{
			std::string title;
			float scenes::stream::global_metric::* data;
		};
		std::vector<subplot> subplots;
		const char * unit;
	};

	static const inline int size_gpu_timestamps = 1 + sizeof(gpu_timestamps) / sizeof(float);

	struct decoder_metric
	{
		// All times are in seconds relative to encode_begin
		float encode_begin;
		float encode_end;
		float send_begin;
		float send_end;
		float received_first_packet;
		float received_last_packet;
		float sent_to_decoder;
		float received_from_decoder;
		float blitted;
		float displayed;
		float predicted_display;
	};

	std::vector<global_metric> global_metrics{300};
	std::vector<std::vector<decoder_metric>> decoder_metrics;
	std::vector<float> axis_scale;
	XrTime last_metric_time = 0;
	int metrics_offset = 0;

	// Used for compact view
	float compact_bandwidth_rx = 0;
	float compact_bandwidth_tx = 0;
	float compact_cpu_time = 0;
	float compact_gpu_time = 0;

	void accumulate_metrics(XrTime predicted_display_time, const std::array<std::shared_ptr<wivrn::shard_accumulator::blit_handle>, decoder_count> & blit_handles, const gpu_timestamps & timestamps);
	void gui_performance_metrics();
	void gui_compact_view();
	void gui_settings(float predicted_display_period);
	void gui_bitrate_settings(float predicted_display_period);
	void gui_foveation_settings(float predicted_display_period);
	void gui_applications();
	void gui_toasts();
	void draw_gui(XrTime predicted_display_time, XrDuration predicted_display_period);
};
} // namespace scenes
