# WiVRn Piano: what this fork changes

An unofficial version of the WiVRn headset app that shows passthrough inside boxes around a real piano, desk or other things, and records rooms so the boxes can be put back after the coordinates jump. Experimental, tested on one Quest 2.

Branch `piano-box`, based on WiVRn v26.11. The headset app works with the normal WiVRn server and adds nothing to the network protocol. The server has one optional change of its own, [layer depth](docs/layer-depth.md), off by default. Written by an AI assistant (Claude), so it must not be sent to WiVRn as a pull request, and its bugs must not be reported there (see their CONTRIBUTING.md and AGENTS.md).

## Our own files (no conflicts expected)

| File | What it is |
|---|---|
| `client/passthrough_box.h` | Geometry of a box and shader values. Plain maths |
| `client/box_set.*` | Named boxes, layouts, how they follow the room, and their part of the settings file |
| `tools/*_test.cpp`, `tools/test-boxes.sh` | Tests for these, without a headset |
| `client/scenes/scan_paint.*`, `client/shaders/scan_paint.glsl` | Paint on measured surfaces: receives and draws it |
| `client/room_guard.*` | Room warnings: settings, boundaries, distances, fading, when to trust the place of the room, floor plan from the PC. Plain maths |
| `client/scenes/guard_view.*`, `client/shaders/room_guard.glsl` | Draws them over the game, and gets the floor plan |
| `client/scenes/stream_guard.cpp` | Their part of the streaming scene, with the marking and moving tool |
| `client/room_edit.h` | Editing by pointing: what the ray of a controller hits, and what dragging does. Plain maths |
| `client/scenes/stream_edit.cpp` | Its part of the streaming scene |
| `client/room_objects.*` | Cutouts, walls, solid boxes, edges and screen zones as one list for the menus, and turning one into another. They are still saved in two places |
| `client/scenes/gui_room.cpp` | The page "Room" with its map and list, and the window of the editor |
| `client/scenes/gui_setting_list.h` | The `setting` struct, moved out of `gui_settings.cpp` so that our page can use it |
| `client/auto_find.h` | Decides when to look for the room without being asked, or to suggest it |
| `client/recording_limit.h` | Longest recording: 30 minutes. It then ends as if A was pressed, with a message a minute before |
| `client/stage_changes.h` | Counts and logs the times the headset moved its coordinates |
| `build-piano.sh`, `install-piano.sh` | Build and install the app |
| `tools/sim/` | Runs the app on a PC with a simulated headset, and its tests: [docs/simulated-headset.md](docs/simulated-headset.md) |
| `server/compositor/scene_depth.*`, `server/compositor/shaders/layer_depth.comp`, `scene_*` | Windows and the game hide each other by distance: [docs/layer-depth.md](docs/layer-depth.md) |
| `tools/depth/`, `build-depth.sh` | Its tests, and building the server on the PC for them |
| `client/utils/pc_property.h` | Reads a message from the PC: a system property on the Quest, a file for the simulated headset |

## Changes in WiVRn's files

| File | What we added | Check after an update |
|---|---|---|
| `client/shaders/reprojection.glsl` | `box_*` values, `box_edge()`, `box_coverage()`, `scan_strip()`, the cut-out at the end of `main()` | The push constants are full (128 bytes): the first box is in them, others in a uniform buffer (binding 1). If WiVRn adds any, the first box must move there too |
| `client/scenes/stream_defoveator.*` | Passes the box values to the shader; a second pipeline for more than one box; the descriptor pool is emptied in `reset_pipelines()` | Order of the push constant struct must match the shader. Specialization constant 2 is ours |
| `client/scenes/stream_defoveator.*`, for the room warnings | `get_renderpass()`, and `on_top`: a function that draws more at the end of the pass of each eye | It must be called with the viewport and scissor of the eye still set |
| `client/scenes/stream.cpp`, `stream.h` | `get_box_uniforms()`, passthrough switched on for the box, corner marking, room scans (`update_scan`, `check_found_room`). While scanning, `get_box_uniforms()` replaces the stream's head position and field of view with the current ones, so the picture follows the head | `render()`: where passthrough is enabled and the layers are added |
| `client/scenes/stream_gui.cpp` | Marking steps, countdown, `gui_room_tool()` (check points, fine-tuning, saved room view), "Room" and "Debug" menu entries. In the editor, the right grip does not move the window unless it points at it | We borrow `stream_tab::foveation_settings` for marking and recording, because the tab list is shared with the server |
| `client/scenes/gui_settings.*` | `settings_debug()`, and hooks for our pages. `setting` is in `gui_setting_list.h` now, `render_settings()` is in the namespace `wivrn::gui` | The `setting` struct and `render_settings()` |
| `client/configuration.*` | `box_*`, `find_room_auto` and `scan_*` settings | The list of saved fields |
| `client/application.cpp` | One line in `poll_events()`: a changed stage space is logged, also in the lobby | |
| `client/scenes/stream_tracking.cpp` | One line: logs the height setting | |
| `client/xr/session.*` | `partial_passthrough`: keeps the headset's boundary visible when only the box shows the room | `update_boundary_visibility()` |
| `client/decoder/raw_decoder.cpp`, `client/render/imgui_impl.cpp` | Only with `WIVRN_SIM`, which the Quest build never sets: RGBA video, and menu labels for the test script | Nothing for the Quest |
| `server/compositor/layer_squasher.*`, `compositor.cpp` | The second shader and its settings file. Without the file the original path runs | `layer_depth.comp` is a copy of Monado's `layer.comp`: compare after an update of Monado |
| `server/CMakeLists.txt`, `cmake/CompileGLSL.cmake` | The new files, depth layers of OpenXR switched on, `squash` and `still_game` for the tests | |
| `CMakeLists.txt`, `tools/CMakeLists.txt` | Option `WIVRN_BUILD_SIM`, off by default | |

## Link with the PC (room scans)

The app and `recorder.py` of [room-scan](https://github.com/dark-swordsman/room-scan) talk over adb:
- App to PC, in the log: `scanrec start <seconds> <begin ns> <end ns> <fps> <scale> <scan|find|add>` (`add`: the recording becomes a part of the saved room; an older recorder treats it as a scan; after `find` comes `meter <mm>`: this app shows `debug.roomscan.match`, and the search should end by itself at that value), `scanroom undo` (take the last addition out), `scanrec stop [ns]`, `scanrec cancel`, `scanfov <left> <right> <up> <down>`, `scanpose ...` (17 values per frame, then the frame number), `scanpoint <n> <x> <y> <z>`, `scanview start`, `scanview stop`, `scanpoints start`, `scanpoints stop`, `scanshift <turn> <x> <y> <z>`, `scanadjust <old x y z yaw> <new x y z yaw>`, `scanbox ...`, `scanroom save <number>`, `scanspace changed <pose or nopose> <x y z> <quaternion>` when the headset moved its coordinates, `scanheight <metres>` when a stream starts and when the height setting changes.
- PC to app, system properties: `debug.roomscan` = `<unix time> <status text>`, `debug.roomscan.box` = `<begin ns / 1000000> <x> <y> <z> <yaw> <width> <depth>`.
- `debug.roomscan.place` = `<same number> <saved room> <yaw> <x> <y> <z>`, written before the box: where the saved room is in the coordinates of the app (turn around the vertical axis, then shift). Also the answer to `scanroom save`. Without it (older recorder) only the piano box is put back.
- `debug.roomscan.match` = `<same number> <mm>`: how far off the room may be, written after every attempt while the PC is looking, and once more before the box. -1: not recognised yet. The app shows it as a bar from red to green above and below the frame number, with a mark at 5 cm (`match_shown()` in `passthrough_box.h`, full where the search ends by itself: setting `find_room_match`). From 5 cm on, A ends the search with `scanrec stop <ns>`, and so does the time limit; the frames go on until the answer comes, for at most 10 seconds. Without this property (older recorder) there is no bar and A does nothing.
- Moving the room by hand ("Adjust the room", `adjust_room()`): `scanview start`, then `scanshift` and `scanadjust` with B. The turn and shift from touched corners are in `room_edit::fit()`, and heights are never taken from a touch.
- Boxes for other programs: `scanthings {"room": ..., "boxes": [...]}` in the log, after a find and when a box changes. The boxes of the layout in use, with the fields of the settings file, in the coordinates of the saved room.
- Rectangles from the PC: the app logs `scanthings get <number>` when the user asks. The PC writes `debug.roomscan.thing.0`, `.1`, ... = `<number> <x> <y> <z> <yaw> <width> <depth> <above> <name>` in room coordinates, then `debug.roomscan.things` = `<number> <count>`, or -1 without the room service. A name that exists already is skipped.
- `debug.roomscan.state` = `<unix time> <saved room or -> <process id of the app that found it, or ->`, every 5 seconds. Without it, or without a saved room, nothing is searched automatically.
- Automatic search (`auto_find.h`, setting `find_room_auto`, on by default): once per run of the app, 3 to 60 seconds after the first stream starts, to the same accuracy as one the user starts (`find_room_match`), for at most 60 seconds. Until piano17 it took the first match within 5 cm, whose turn could be 1.5 degrees off. Later the app only suggests it, when the headset changed its coordinates, the head position jumped, or tracking was lost for more than 3 seconds. Nothing moves without an answer from the PC, and an answer in older coordinates is ignored.
- Paint: the app connects to `127.0.0.1:47600`, which adb forwards to the PC. The PC sends squares of 8 bytes: x, y, z in cm and a kind, as 16 bit numbers. Kind 0 to 3 is paint (6 cm squares) by quality, 4 a detail and 5 a surface of the saved room. From 16 it is a saved check point: 16 + 4 x number, and the position is in mm instead. **App and PC side must match:** up to piano10 the steps were 6 cm.
- Floor plan for the room warnings: the app logs `scanguard start` and connects to `127.0.0.1:47601` for up to 50 seconds. `guard.py` on the PC sends one line of json (`version` 1, `room`, `floor`, `dots`, `lines`, `suggestions`, those on an upper floor with their own floor height `y`), then 3 numbers per dot and 6 per line, 16 bit, in mm, in room coordinates, and closes. At most 40,000 dots, 8,000 lines, 24 suggestions: the limits are in `room_guard.h` and `guard.py`. A plan of another version, a damaged one, or one of another room is ignored.
- `debug.roomscan.plan` = `<number that changes with the saved room> <recordings added to it>`. The app then asks for the floor plan again: adding to a room keeps its name and coordinates.
- In the picture, while scanning: a black strip with 20 blue cells holding the frame number. Paint is pure blue, and the scanner reads only red. Strip layout: `scan_strip()` in the shader, `scan_code()` in `passthrough_box.h`, `code()` in `live.py`; change all three together.

## Boxes and layouts

Settings file (`client.json`): `box_enabled` (all boxes on or off), `box_layout` (number of the layout in use, from 0), and

    "box_layouts": [{"name": "Layout 1", "boxes": [
      {"name": "Piano", "enabled": true, "one_sided": false, "piano": true, "anchored": true,
       "x": 0, "y": 0.8, "z": -1, "yaw": 0, "width": 1.2, "depth": 0.3, "above": 0.25, "below": 0.05, "front": 0.1, "sides": 0.03}]}],
    "box_room": {"name": "20260101-120000", "yaw": 0, "x": 0, "y": 0, "z": 0}

- Positions are in the headset's stage space, in metres. `box_room` is where the saved room was when it was last found; a box with `anchored` belongs to that place and moves along at the next find. `piano` marks the box that is saved with the room on the PC.
- The settings of piano11 (`box_x`, `box_width`, ...) become one box called "Piano". They are still written, so going back to piano11 keeps that box and loses the others.
- **At most 32 cutouts in a layout, 8 layouts. The 8 nearest in view are drawn.** Every one in view costs one more ray test per pixel; 8 bounds the worst case. One uses the same shader path as before, those outside of the picture are skipped on the CPU. The cost of many has not been measured on a Quest.
- **When a box shows:** by default it fades in when the head or a controller comes closer than "Appears at" on the page "Room" (`room_guard.show`, 0.7 m), like the walls, also while the room warnings are off. A box can have its own distance (`"shown_from": "own", "distance": 1.5`) or always show (`"shown_from": "always"`). The same fields work for boundaries; there, the distance of full strength grows and shrinks along. On the page "Boxes" and while editing, all boxes show.
- "Only from the front" is decided on the CPU: behind the back face of the box, it is not drawn. No cost for the shader.

## The page "Room"

Everything the user marked is one list: walls, solid boxes and edges warn, cutouts show the real room.

- **Map:** the room from above, up is where the user looked when the page was opened. Pressing something chooses it. Things on another floor are faint.
- **List:** nearest first, six per page, with a filter for each kind and a switch for each thing. The order stays while the page is open.
- **The chosen thing** has the same settings whatever it is: name, kind, in use, when it appears, height of its top and bottom above the recorded floor, position, delete. Choosing another kind keeps place, size, name and distance. The cutout that is saved with the room (`piano`) cannot become something else.
- The space around a cutout (`above`, `front`, `sides`, `below`) has no sliders of its own any more: drag its sides in the editor, or set top and bottom.
- `room_objects::type` is the place for new kinds, such as zones that trigger something.

## Editing by pointing

"Edit by pointing", on the page "Room". Cutouts are blue, boundaries orange, the chosen one green.

- The trigger of the right controller chooses what it points at. Trigger again and drag: the thing itself, or one of its dots (sides, top and bottom, ends of a wall or edge). While dragging, the stick turns it and moves it closer or away. Walls and solid boxes stay at their height until they are lifted by more than 12 cm; then they follow.
- The grip takes hold of whatever the controller points at, without choosing it first.
- Near the upper or lower edge of a wall or solid box, or the end of a wall, that side is dragged, also without aiming at the dot. Heights jump to the floor and to the tops and bottoms of things within 3 m (5 cm).
- Walls that meet within 3 cm stay joined, unless "Keep corners together" is off. The end of a wall jumps to another corner within 8 cm.
- The window at the left has the same settings as the page, delete, and undo (30 steps, until the editor is closed or the headset moves its coordinates). B cancels a drag, or closes the editor.
- Boundaries can only be edited while the place of the room is known. Otherwise they would be wrong after the next find.

## Room warnings

**A help for moving around, not a safety system: the headset's own boundary stays on.** They only know the room as it was recorded. All of it is off until chosen, on the page "Room". While all three switches are off, nothing is computed, drawn or asked from the PC.

- **Only while the user moves** (`room_guard.moving_only`, off by default): `motion` in `room_guard.h` looks at the head alone. More than `moving_speed` (0.25 m/s) from where it was half a second ago, or half a metre from where it came to rest, counts as moving, and everything stays for `moving_hold` seconds (25) after that. Boundaries set to "Always" are hidden too, cutouts are not. Hands do not count: with this on, nothing warns somebody who reaches out from a seat.
- **Warning dots:** red circles on surfaces of the saved room, from the floor plan.
- **Boundaries:** walls, boxes and edges placed by the user, or suggested by the PC and accepted one by one. They are kept in the coordinates of the saved room, so they follow every find. When a new recording is saved as the room, they move along if the old room was found in the same run of the app; otherwise they stay with the old room and are not shown.
- **Outline:** faint lines on the floor.

Settings (`room_guard` in `client.json`, defaults): `dots`, `boundaries`, `outline` (false), `suggestions` (true: show the ones from the PC on the page "Room"), `show` 0.7 and `full` 0.3 (metres: starts to show, full strength), `above` 0.3 (metres: how far up a hand or the head reaches), `dots_strength` 0.8, `boundaries_strength` 0.8, `outline_strength` 0.25, `outline_range` 3. Boundaries: `room_boundaries`, at most 500. The fixed values (5 cm of slack, fading times, jumps) are in `room_guard.h` and `.cpp`.

**Marking walls:** touch one corner after another with the controller and press A; each press after the first makes a wall from the last corner. A press within 12 cm of the first corner closes the room and finishes. B finishes, holding B takes the last corner back, the sticks set the top and bottom of the next walls.

**Stairs and other floors:** what is marked by somebody whose head is more than 2 m above the recorded floor stands on the floor they are on (head height minus 1.6 m). A wall between two floors reaches from the lower one to the usual height over the upper one. Things whose top is more than 2.1 m below the head do not warn. Settings without `room_boundaries_version` 2 have walls from upstairs that hang too low: they are raised when loaded.

**Screen zones:** a zone where the PC shows its monitors at fixed places while the user is inside. They are saved with the boundaries (`"shape": "zone"`), have a number that is never used twice, and never warn. The app only marks them and has the buttons; it logs `scanzones {...}` and `scanscreens arrange|done|clear NUMBER`, and reads the state from the property `debug.roomscan.screens` (`<unix time> <state> <zone>`). The rest is in [room-scan](https://github.com/dark-swordsman/room-scan) (`docs/SCREENS.md`), and it needs a WayVR that can do it, which the normal one can't.

How it decides:
- Distance is horizontal, to the nearest of the head and both controllers. Height only counts for things overhead: they are ignored until a hand or the head is less than `above` below them. Hands without controllers don't count.
- **The place of the room must be known:** found (or saved) in this run of the app, and nothing suspicious since. A changed stage space, a jump of the head, or more than 3 seconds without tracking hides everything at once, with a message. A new find brings it back, or "It is right" on the page.
- Cost on the Quest: one draw after the picture, in the same render pass. At most 12,000 dots, only from 50 cm squares of floor that reach within `show`. Not measured on a headset yet.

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
