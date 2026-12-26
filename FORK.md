# WiVRn Piano: what this fork changes

An unofficial version of the WiVRn headset app that shows passthrough inside boxes around a real piano, desk or other things, and records rooms so the boxes can be put back after the coordinates jump. Experimental, tested on one Quest 2.

Branch `piano-box`, based on WiVRn v26.11. Only the headset app is changed: it works with the normal WiVRn server and adds nothing to the network protocol. Written by an AI assistant (Claude), so it must not be sent to WiVRn as a pull request, and its bugs must not be reported there (see their CONTRIBUTING.md and AGENTS.md).

## Our own files (no conflicts expected)

| File | What it is |
|---|---|
| `client/passthrough_box.h` | Geometry of a box and shader values. Plain maths |
| `client/box_set.*` | Named boxes, layouts, how they follow the room, and their part of the settings file |
| `tools/*_test.cpp`, `tools/test-boxes.sh` | Tests for these, without a headset |
| `client/scenes/scan_paint.*`, `client/shaders/scan_paint.glsl` | Paint on measured surfaces: receives and draws it |
| `client/auto_find.h` | Decides when to look for the room without being asked, or to suggest it |
| `client/recording_limit.h` | Longest recording: 30 minutes. It then ends as if A was pressed, with a message a minute before |
| `client/stage_changes.h` | Counts and logs the times the headset moved its coordinates |
| `client/utils/pc_property.h` | Reads the short messages from the PC |
| `build-piano.sh`, `install-piano.sh` | Build and install the app |
| `tools/sim/` | Runs the app on a PC with a simulated headset, and its tests: [docs/simulated-headset.md](docs/simulated-headset.md) |
| `client/utils/pc_property.h` | Reads a message from the PC: a system property on the Quest, a file for the simulated headset |

## Changes in WiVRn's files

| File | What we added | Check after an update |
|---|---|---|
| `client/shaders/reprojection.glsl` | `box_*` values, `box_edge()`, `box_coverage()`, `scan_strip()`, the cut-out at the end of `main()` | The push constants are full (128 bytes): the first box is in them, others in a uniform buffer (binding 1). If WiVRn adds any, the first box must move there too |
| `client/scenes/stream_defoveator.*` | Passes the box values to the shader; a second pipeline for more than one box; the descriptor pool is emptied in `reset_pipelines()` | Order of the push constant struct must match the shader. Specialization constant 2 is ours |
| `client/scenes/stream.cpp`, `stream.h` | `get_box_uniforms()`, passthrough switched on for the box, corner marking, room scans (`update_scan`, `check_found_room`). While scanning, `get_box_uniforms()` replaces the stream's head position and field of view with the current ones, so the picture follows the head | `render()`: where passthrough is enabled and the layers are added |
| `client/scenes/stream_gui.cpp` | Marking steps, countdown, `gui_room_tool()` (check points, fine-tuning, saved room view), "Boxes" and "Debug" menu entries | We borrow `stream_tab::foveation_settings` for marking and recording, because the tab list is shared with the server |
| `client/scenes/gui_settings.*` | `settings_passthrough_box()`, `settings_debug()` and their hooks | The `setting` struct and `render_settings()` |
| `client/configuration.*` | `box_*`, `find_room_auto` and `scan_*` settings | The list of saved fields |
| `client/application.cpp` | One line in `poll_events()`: a changed stage space is logged, also in the lobby | |
| `client/scenes/stream_tracking.cpp` | One line: logs the height setting | |
| `client/xr/session.*` | `partial_passthrough`: keeps the headset's boundary visible when only the box shows the room | `update_boundary_visibility()` |
| `client/decoder/raw_decoder.cpp`, `client/render/imgui_impl.cpp` | Only with `WIVRN_SIM`, which the Quest build never sets: RGBA video, and menu labels for the test script | Nothing for the Quest |
| `CMakeLists.txt`, `tools/CMakeLists.txt` | Option `WIVRN_BUILD_SIM`, off by default | |

## Link with the PC (room scans)

The app and `recorder.py` of [room-scan](https://github.com/dark-swordsman/room-scan) talk over adb:
- App to PC, in the log: `scanrec start <seconds> <begin ns> <end ns> <fps> <scale> <scan|find>`, `scanrec stop [ns]`, `scanrec cancel`, `scanfov <left> <right> <up> <down>`, `scanpose ...` (17 values per frame, then the frame number), `scanpoint <n> <x> <y> <z>`, `scanview start`, `scanview stop`, `scanpoints start`, `scanpoints stop`, `scanshift <turn> <x> <y> <z>`, `scanadjust <old x y z yaw> <new x y z yaw>`, `scanbox ...`, `scanroom save <number>`, `scanspace changed <pose or nopose> <x y z> <quaternion>` when the headset moved its coordinates, `scanheight <metres>` when a stream starts and when the height setting changes.
- PC to app, system properties: `debug.roomscan` = `<unix time> <status text>`, `debug.roomscan.box` = `<begin ns / 1000000> <x> <y> <z> <yaw> <width> <depth>`.
- `debug.roomscan.place` = `<same number> <saved room> <yaw> <x> <y> <z>`, written before the box: where the saved room is in the coordinates of the app (turn around the vertical axis, then shift). Also the answer to `scanroom save`. Without it (older recorder) only the piano box is put back.
- Boxes for other programs: `scanthings {"room": ..., "boxes": [...]}` in the log, after a find and when a box changes. The boxes of the layout in use, with the fields of the settings file, in the coordinates of the saved room.
- Rectangles from the PC: the app logs `scanthings get <number>` when the user asks. The PC writes `debug.roomscan.thing.0`, `.1`, ... = `<number> <x> <y> <z> <yaw> <width> <depth> <above> <name>` in room coordinates, then `debug.roomscan.things` = `<number> <count>`, or -1 without the room service. A name that exists already is skipped.
- `debug.roomscan.state` = `<unix time> <saved room or -> <process id of the app that found it, or ->`, every 5 seconds. Without it, or without a saved room, nothing is searched automatically.
- Automatic search (`auto_find.h`, setting `find_room_auto`, on by default): once per run of the app, 3 to 60 seconds after the first stream starts, for at most 20 seconds. Later the app only suggests it, when the headset changed its coordinates, the head position jumped, or tracking was lost for more than 3 seconds. Nothing moves without an answer from the PC, and an answer in older coordinates is ignored.
- Paint: the app connects to `127.0.0.1:47600`, which adb forwards to the PC. The PC sends squares of 8 bytes: x, y, z in cm and a kind, as 16 bit numbers. Kind 0 to 3 is paint (6 cm squares) by quality, 4 a detail and 5 a surface of the saved room. From 16 it is a saved check point: 16 + 4 x number, and the position is in mm instead. **App and PC side must match:** up to piano10 the steps were 6 cm.
- In the picture, while scanning: a black strip with 20 blue cells holding the frame number. Paint is pure blue, and the scanner reads only red. Strip layout: `scan_strip()` in the shader, `scan_code()` in `passthrough_box.h`, `code()` in `live.py`; change all three together.

## Boxes and layouts

Settings file (`client.json`): `box_enabled` (all boxes on or off), `box_layout` (number of the layout in use, from 0), and

    "box_layouts": [{"name": "Layout 1", "boxes": [
      {"name": "Piano", "enabled": true, "one_sided": false, "piano": true, "anchored": true,
       "x": 0, "y": 0.8, "z": -1, "yaw": 0, "width": 1.2, "depth": 0.3, "above": 0.25, "below": 0.05, "front": 0.1, "sides": 0.03}]}],
    "box_room": {"name": "20260101-120000", "yaw": 0, "x": 0, "y": 0, "z": 0}

- Positions are in the headset's stage space, in metres. `box_room` is where the saved room was when it was last found; a box with `anchored` belongs to that place and moves along at the next find. `piano` marks the box that is saved with the room on the PC.
- The settings of piano11 (`box_x`, `box_width`, ...) become one box called "Piano". They are still written, so going back to piano11 keeps that box and loses the others.
- **At most 8 boxes in a layout, 8 layouts.** Every box in view costs one more ray test per pixel; 8 bounds the worst case. One box uses the same shader path as before, boxes outside of the picture are skipped on the CPU. The cost of many boxes has not been measured on a Quest.
- "Only from the front" is decided on the CPU: behind the back face of the box, it is not drawn. No cost for the shader.

## Moving to a new WiVRn version

1. `git fetch upstream --tags`, then `git switch -c piano-box-<version> piano-box` and `git merge v<version>`. The old branch stays as a way back.
2. Fix conflicts with the table above. `git diff v<version> -- client` should then show only our changes.
3. After a first build, test our logic: `./tools/test-boxes.sh`.
4. Raise `PIANO_REV` and set the version in `build-piano.sh` (`wivrn_version`), build, close VR, run `./install-piano.sh`.
5. On the headset: the box shows the piano and stays still, marking works, Debug > Record gives a scan.
3. Test the geometry: `g++ -O2 -std=c++20 -Iclient tools/passthrough_box_test.cpp -o /tmp/box-test && /tmp/box-test`.
4. Run the tests in the simulated headset: `tools/sim/build.sh`, then `tools/sim/test.py`.
5. Raise `PIANO_REV` and set the version in `build-piano.sh` (`wivrn_version`), build, close VR, run `./install-piano.sh`.
6. On the headset: the box shows the piano and stays still, marking works, Debug > Record gives a scan.

The server on the PC should be the same WiVRn version as the app. Keep `ks.keystore` and `gradle.properties` (the signing key) private and backed up: without them an update can't replace the installed app. `upstream` is the official WiVRn; pushing to it is switched off on purpose. `origin` is our own fork.

## Version numbers (to decide)

Now: `26.11-piano9`, WiVRn's version and our build number. Proposal: our own version first, with the WiVRn version as an attached label, such as `1.2.0+wivrn26.11`.
- Our number says what changed for users of the fork. Moving to a new WiVRn raises our middle number, even without new features, because the app behaves differently.
- The label shows which server version fits.
- Android only compares `versionCode`, a whole number that must always go up. Keep it a plain counter (`PIANO_REV`), separate from both.
- Check first how the WiVRn server uses the version text when the headset connects.

## License

This fork, including the files we added, is GPL 3 or later like WiVRn. Our separate PC tools ([room-scan](https://github.com/dark-swordsman/room-scan)) are MIT. Keep code that other projects should reuse out of the fork, and never copy WiVRn code into the MIT tools.
