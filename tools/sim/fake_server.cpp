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

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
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

// RGBA, see raw_decoder.cpp. One line at a time, one thing at a time, so the compiler can work on 8 pixels at once
// Every pixel is used four times: it only has to follow the head and be recognisable, but the app works with the full size
static void draw(std::vector<uint8_t> & out, int full, const XrPosef & pose, const XrFovf & fov)
{
	out.resize(full * full * 4);
	const int size = full / 2;
	const glm::mat3 m = glm::mat3_cast(glm::quat(pose.orientation.w, pose.orientation.x, pose.orientation.y, pose.orientation.z));
	const glm::vec3 o{pose.position.x, pose.position.y, pose.position.z};
	const float l = std::tan(fov.angleLeft), r = std::tan(fov.angleRight), u = std::tan(fov.angleUp), b = std::tan(fov.angleDown);
	struct sphere
	{
		glm::vec3 from, colour;
		float radius, c;
	};
	std::array<sphere, 8> spheres;
	for (int i = 0; i < 8; ++i)
	{
		const float a = i * float(M_PI) / 4, radius = i & 1 ? 0.7 : 1.2;
		const glm::vec3 from = o - glm::vec3{6 * std::sin(a), 1.2f + (i & 1), -6 * std::cos(a)};
		spheres[i] = {from, 0.5f + 0.4f * glm::vec3{std::sin(i * 1.f), std::sin(i * 2.f + 1), std::sin(i * 3.f + 2)}, radius, glm::dot(from, from) - radius * radius};
	}
	const glm::vec3 haze{0.75, 0.55, 0.75}, top{0.08, 0.1, 0.3}, sun{0.4, 0.8, 0.45};
	std::vector<float> lines(size * 7);
	float * dx = lines.data(), *dy = dx + size, *dz = dy + size, *best = dz + size, *cr = best + size, *cg = cr + size, *cb = cg + size;
	for (int y = 0; y < size; ++y)
	{
		const float v = u + (b - u) * (y + 0.5f) / size;
#pragma GCC ivdep
		for (int x = 0; x < size; ++x)
		{
			const float h = l + (r - l) * (x + 0.5f) / size, n = 1 / std::sqrt(h * h + v * v + 1);
			dx[x] = (m[0].x * h + m[1].x * v - m[2].x) * n;
			dy[x] = (m[0].y * h + m[1].y * v - m[2].y) * n;
			dz[x] = (m[0].z * h + m[1].z * v - m[2].z) * n;
			// Floor or sky
			const bool down = dy[x] < -1e-4f;
			const float t = down ? -o.y / dy[x] : 1e9f;
			const float sky = std::sqrt(std::max(dy[x], 0.f)), light = 0.45f + 0.55f * sun.y, fog = down ? 1 - std::exp(-t * 0.05f) : sky;
			const int tile = (int(std::floor(o.x + dx[x] * std::min(t, 1e4f))) + int(std::floor(o.z + dz[x] * std::min(t, 1e4f)))) & 1;
			best[x] = t;
			cr[x] = down ? (tile ? 0.25f : 0.5f) * light * (1 - fog) + haze.x * fog : haze.x * (1 - fog) + top.x * fog;
			cg[x] = down ? (tile ? 0.3f : 0.55f) * light * (1 - fog) + haze.y * fog : haze.y * (1 - fog) + top.y * fog;
			cb[x] = down ? (tile ? 0.4f : 0.65f) * light * (1 - fog) + haze.z * fog : haze.z * (1 - fog) + top.z * fog;
		}
		for (const sphere & s: spheres)
		{
			// Skip a sphere whose cone misses the line: its middle is far from the plane through the eye and the line
			glm::vec3 normal = glm::normalize(glm::cross(m * glm::vec3{0, v, -1}, m[0]));
			if (std::abs(glm::dot(normal, s.from)) > s.radius)
				continue;
#pragma GCC ivdep
			for (int x = 0; x < size; ++x)
			{
				const float q = s.from.x * dx[x] + s.from.y * dy[x] + s.from.z * dz[x], disc = q * q - s.c, t = -q - std::sqrt(std::max(disc, 0.f));
				const bool hit = (disc >= 0) & (t >= 0.05f) & (t <= best[x]);
				const float facing = ((s.from.x + dx[x] * t) * sun.x + (s.from.y + dy[x] * t) * sun.y + (s.from.z + dz[x] * t) * sun.z) / s.radius;
				const float light = 0.45f + 0.55f * std::max(0.f, facing), fog = 1 - std::exp(-t * 0.05f);
				best[x] = hit ? t : best[x];
				cr[x] = hit ? s.colour.x * light * (1 - fog) + haze.x * fog : cr[x];
				cg[x] = hit ? s.colour.y * light * (1 - fog) + haze.y * fog : cg[x];
				cb[x] = hit ? s.colour.z * light * (1 - fog) + haze.z * fog : cb[x];
			}
		}
		uint32_t * p = reinterpret_cast<uint32_t *>(out.data()) + y * 2 * full;
#pragma GCC ivdep
		for (int x = 0; x < size; ++x)
			p[2 * x] = p[2 * x + 1] = uint32_t(std::clamp(cr[x], 0.f, 1.f) * 255.f) | uint32_t(std::clamp(cg[x], 0.f, 1.f) * 255.f) << 8 | uint32_t(std::clamp(cb[x], 0.f, 1.f) * 255.f) << 16 | 0xff000000u;
		memcpy(p + full, p, full * 4);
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

	std::array<std::vector<uint8_t>, 2> pictures;
	to_headset::video_stream_data_shard::view_info_t drawn{};
	bool still = false, was_still = false;
	XrPosef head{};
	auto next = std::chrono::steady_clock::now();
	uint64_t sent = 0;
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
			const auto & p = head = device.pose;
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
		if (still = memcmp(&view.pose, &drawn.pose, sizeof(view.pose)) == 0 and memcmp(&view.fov, &drawn.fov, sizeof(view.fov)) == 0; not still)
			for (int eye = 0; eye < 2; ++eye)
				draw(pictures[eye], size, view.pose[eye], view.fov[eye]);
		drawn = view;
		if (still and was_still and frame % 3)
			continue; // Nothing new: ten pictures a second are enough
		if (still and not was_still)
			printf("still %.6f %.6f %.6f %.6f %.6f %.6f %.6f\n", head.position.x, head.position.y, head.position.z, head.orientation.x, head.orientation.y, head.orientation.z, head.orientation.w); // For the test script: the picture has caught up with the head
		was_still = still;

		try
		{
			for (uint8_t eye = 0; eye < 2; ++eye)
			{
				std::span<uint8_t> left = pictures[eye];
				for (uint16_t i = 0; not left.empty(); ++i)
				{
					to_headset::video_stream_data_shard shard{};
					shard.stream_item_idx = eye;
					shard.frame_idx = sent;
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
			++sent;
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
