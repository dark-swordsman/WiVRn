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

// Stand-in for the WiVRn server, for the simulated headset. No encryption, no audio, uncompressed video:
// a made-up place drawn from where the headset is. Usage: fake_server <port> <size> <fps>

#include "protocol_version.h"
#include "wivrn_packets.h"
#include "wivrn_sockets.h"

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <ctime>
#include <glm/glm.hpp>
#include <glm/gtc/quaternion.hpp>
#include <mutex>
#include <poll.h>
#include <thread>

using namespace wivrn;
using namespace std::chrono_literals;
using control_socket = typed_socket<TCP, from_headset::packets, to_headset::packets>;

static XrTime now()
{
	timespec t{};
	clock_gettime(CLOCK_MONOTONIC, &t); // The headset runs on this computer: same clock
	return t.tv_sec * 1'000'000'000ll + t.tv_nsec;
}

static glm::vec3 world(glm::vec3 o, glm::vec3 d)
{
	float best = 1e9;
	glm::vec3 colour = glm::mix(glm::vec3{0.75, 0.55, 0.75}, glm::vec3{0.08, 0.1, 0.3}, std::sqrt(std::max(d.y, 0.f)));
	const auto shade = [&](float t, glm::vec3 c, glm::vec3 n) {
		if (t < 0.05f or t > best)
			return;
		best = t;
		const float light = 0.45f + 0.55f * std::max(0.f, glm::dot(n, glm::vec3{0.4, 0.8, 0.45}));
		colour = glm::mix(c * light, glm::vec3{0.75, 0.55, 0.75}, 1 - std::exp(-t * 0.05f));
	};
	if (d.y < -1e-4f)
	{
		const float t = -o.y / d.y;
		const glm::vec3 p = o + d * t;
		shade(t, (int(std::floor(p.x)) + int(std::floor(p.z))) & 1 ? glm::vec3{0.25, 0.3, 0.4} : glm::vec3{0.5, 0.55, 0.65}, {0, 1, 0});
	}
	for (int i = 0; i < 8; ++i)
	{
		const float a = i * float(M_PI) / 4;
		const glm::vec3 c{6 * std::sin(a), 1.2f + (i & 1), -6 * std::cos(a)};
		const float r = i & 1 ? 0.7 : 1.2;
		const glm::vec3 oc = o - c;
		const float b = glm::dot(oc, d), disc = b * b - glm::dot(oc, oc) + r * r;
		if (disc < 0)
			continue;
		const float t = -b - std::sqrt(disc);
		shade(t, 0.5f + 0.4f * glm::vec3{std::sin(i * 1.f), std::sin(i * 2.f + 1), std::sin(i * 3.f + 2)}, (oc + d * t) / r);
	}
	return colour;
}

// RGBA, see raw_decoder.cpp
static void draw(std::vector<uint8_t> & out, int size, const XrPosef & pose, const XrFovf & fov)
{
	out.resize(size * size * 4);
	const glm::quat q(pose.orientation.w, pose.orientation.x, pose.orientation.y, pose.orientation.z);
	const glm::mat3 m = glm::mat3_cast(q);
	const glm::vec3 o{pose.position.x, pose.position.y, pose.position.z};
	const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight), u = std::tan(fov.angleUp), b = std::tan(fov.angleDown);
	uint8_t * p = out.data();
	for (int y = 0; y < size; ++y)
		for (int x = 0; x < size; ++x)
		{
			const glm::vec3 d = glm::normalize(m * glm::vec3{l + (r - l) * (x + 0.5f) / size, u + (b - u) * (y + 0.5f) / size, -1});
			const glm::vec3 c = glm::clamp(world(o, d), 0.f, 1.f) * 255.f;
			*p++ = c.r;
			*p++ = c.g;
			*p++ = c.b;
			*p++ = 255;
		}
}

int main(int argc, char ** argv)
{
	setvbuf(stdout, nullptr, _IOLBF, 0);
	const int port = argc > 1 ? atoi(argv[1]) : 9757;
	const uint16_t size = argc > 2 ? atoi(argv[2]) : 640;
	const int fps = argc > 3 ? atoi(argv[3]) : 30;

	TCPListener listener(port);
	printf("listening\n");
	control_socket socket = listener.accept<control_socket>().first;

	const auto receive = [&] {
		while (true)
		{
			if (auto packet = socket.receive_pending())
				return std::move(*packet);
			pollfd p{.fd = socket.get_fd(), .events = POLLIN};
			if (::poll(&p, 1, 1000) <= 0)
				continue;
			if (auto packet = socket.receive())
				return std::move(*packet);
		}
	};

	const auto hello = std::get<from_headset::crypto_handshake>(receive());
	if (hello.protocol_version != protocol_version)
	{
		printf("the app speaks another version of the protocol\n");
		return 1;
	}
	socket.send(to_headset::crypto_handshake{.state = to_headset::crypto_handshake::crypto_state::encryption_disabled});
	(void)std::get<from_headset::crypto_handshake>(receive());
	socket.send(to_headset::handshake{.stream_port = -1});
	(void)std::get<from_headset::handshake>(receive());
	socket.send(to_headset::handshake{.stream_port = -1});
	const auto info = std::get<from_headset::headset_info_packet>(receive());
	printf("connected, passthrough %s\n", info.passthrough ? "yes" : "no");

	const float refresh_rate = info.available_refresh_rates.empty() ? 60 : info.available_refresh_rates.front();
	socket.send(to_headset::tracking_control{.pattern = {{.device = device_id::HEAD, .prediction_ns = 30'000'000}}});
	socket.send(to_headset::video_stream_description{
	        .width = size,
	        .height = size,
	        .codec = {video_codec::raw, video_codec::raw, video_codec::raw},
	        .frame_rate = float(fps),
	        .refresh_rate = refresh_rate,
	});

	std::mutex mutex;
	std::optional<from_headset::tracking> tracking;
	std::atomic<bool> quit = false;
	std::thread receiver([&] {
		try
		{
			while (not quit)
			{
				auto packet = receive();
				if (auto * t = std::get_if<from_headset::tracking>(&packet))
				{
					if (t->view_flags and not t->device_poses.empty())
					{
						std::lock_guard lock(mutex);
						tracking = *t;
					}
				}
				else if (auto * tab = std::get_if<from_headset::stream_tab_changed>(&packet))
					printf("tab %d\n", int(tab->tab));
				else if (std::holds_alternative<from_headset::get_application_list>(packet))
					socket.send(to_headset::application_list{});
			}
		}
		catch (std::exception & e)
		{
			printf("disconnected: %s\n", e.what());
			quit = true;
		}
	});

	auto next = std::chrono::steady_clock::now();
	for (uint64_t frame = 0; not quit; ++frame)
	{
		next += std::chrono::microseconds(1'000'000 / fps);
		std::this_thread::sleep_until(next);
		std::optional<from_headset::tracking> t;
		{
			std::lock_guard lock(mutex);
			t = tracking;
		}
		if (not t)
			continue;

		to_headset::video_stream_data_shard::view_info_t view{.display_time = t->timestamp};
		for (const auto & device: t->device_poses)
		{
			if (device.device != device_id::HEAD)
				continue;
			const auto & p = device.pose;
			const glm::quat q(p.orientation.w, p.orientation.x, p.orientation.y, p.orientation.z);
			for (int i = 0; i < 2; ++i)
			{
				const auto & v = t->views[i];
				const glm::quat e = q * glm::quat(v.pose.orientation.w, v.pose.orientation.x, v.pose.orientation.y, v.pose.orientation.z);
				const glm::vec3 o = q * glm::vec3{v.pose.position.x, v.pose.position.y, v.pose.position.z};
				view.pose[i] = {{e.x, e.y, e.z, e.w}, {p.position.x + o.x, p.position.y + o.y, p.position.z + o.z}};
				view.fov[i] = v.fov;
				view.foveation[i] = {.x = {size}, .y = {size}};
			}
		}

		const XrTime begin = now();
		std::array<std::vector<uint8_t>, 2> pictures;
		std::thread right([&] { draw(pictures[1], size, view.pose[1], view.fov[1]); });
		draw(pictures[0], size, view.pose[0], view.fov[0]);
		right.join();

		try
		{
			for (uint8_t eye = 0; eye < 2; ++eye)
			{
				std::span<uint8_t> left = pictures[eye];
				for (uint16_t i = 0; not left.empty(); ++i)
				{
					to_headset::video_stream_data_shard shard{};
					shard.stream_item_idx = eye;
					shard.frame_idx = frame;
					shard.shard_idx = i;
					shard.payload = left.first(std::min<size_t>(left.size(), to_headset::video_stream_data_shard::max_payload_size));
					left = left.subspan(shard.payload.size());
					if (i == 0)
						shard.view_info = view;
					if (left.empty())
						shard.timing_info = {begin, now(), now(), now()};
					socket.send(std::move(shard));
				}
			}
		}
		catch (std::exception & e)
		{
			printf("disconnected: %s\n", e.what());
			break;
		}
	}
	quit = true;
	::shutdown(socket.get_fd(), SHUT_RDWR);
	receiver.join();
}
