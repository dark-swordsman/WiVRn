# Simulated headset

Runs the app on a Linux PC, without a headset and without anybody wearing one. A script moves the head and the controllers, presses buttons, reads the app's log and looks at the picture. For testing the piano box, room scans and the tools around them before trying them on a Quest.

Nothing touches a real VR setup: every run has its own network, home folder and OpenXR runtime, and everything it starts ends with it. It can run next to a real WiVRn, SteamVR and the room scan recorder.

## Run

```sh
tools/sim/build.sh                                  # once, and after changes to the app. Everything goes to build-sim/ (JOBS=8 by default)
~/Projects/room-scan/.venv/bin/python tools/sim/test.py          # all tests; -l lists them, names run only those
```

Needs a graphics card with Vulkan, Python with numpy, opencv and cupy (the environment of [room-scan](https://github.com/dark-swordsman/room-scan) has them), KTX tools in `~/.local/share/ktx-tools`, and `unshare`. The tests `scanner` and `replay` need room-scan itself in `~/Projects/room-scan` or in `$ROOM_SCAN`; they work on a private copy and only read its scans. Videos and the scanner tests need an NVIDIA card.

| Option | |
|---|---|
| `-j 4` | how many tests at the same time (3). Each starts its own headset. Four at once give the same results as one, also while something is being compiled |
| `--point` | point at every menu item with the controller instead of pressing it directly |
| `--record` | videos of what the headset shows and of the room from outside, in a new folder in `/data/Videos/WiVRn-Piano-sim` (`--videos` for another place) |
| `--live FOLDER` | keeps `first-person.jpg` and `external.jpg` up to date there. The file `rate` next to that folder says how many a second, 1 to 30. Without the option: `~/.local/state/work-view/live`, if that exists; `--live off` for none. With `--camera` only when asked for: it halves the number of camera pictures a second |
| `--profile` | what each part costs (processor, graphics, encoder, memory), and what the script waited for |
| `--camera real` | instead of the tests: scans and finds the made-up room with a flawed camera picture, see below |

With `WORK_VIEW_NAME=<name>` set, the progress is in `~/.local/state/work-view/tests/<name>.json`: passed, failed, total, and the test that is running.

Videos called `made-up-room` show nothing real. Those called `REAL-SCAN` contain a scan of a real home: don't publish them.

Logs and pictures of the last run of each test are in `build-sim/run/<test>/`: `app.log`, `monado.log`, `server.log`, and `failed.png` after a failure. In the pictures, the plain green colour is where the headset would show the real room.

## Write a test

```python
@test
def my_test():
    """what must be true"""
    h = ready(BOX)                               # app connected, with a saved box
    page(h, 'Debug'); m = h.mark(); h.click('Record')            # buttons by their text
    h.wait('scanrec start', m)                                   # a line in the app's log, after the mark
    h.move(.5, head=[.2, 1.5, .1], look=(10, -5))                # metres; degrees to the left and up
    h.press('right', 'a')                                        # a, b, trigger, squeeze, stick_click
    p = h.settle(); x, y = p.at([0, 1.2, -2]); p.eye(0)[int(y), int(x)]       # what is seen at a point of the room; alpha 0 = real room
```

Don't use fixed pauses: on a busy PC they are too short. `h.settle()` waits until the picture has caught up with the head and stopped changing, `h.frames(5)` until the app has seen the last change, `recording(h, m)` for the end of the countdown, `until(...)` for anything else. Button presses and stick movements last a number of frames, so they do the same at any speed.

## Parts

| | |
|---|---|
| `tools/sim/build.sh`, `monado.patch` | Builds the app with `-DWIVRN_BUILD_SIM=ON`, and Monado with its "remote" headset, which takes positions and buttons over the network |
| `headset.py` | Starts everything, moves, points and clicks, takes pictures |
| `fake_server.cpp` | Stands in for the WiVRn server: a made-up world, as uncompressed video; coarse on purpose, and only drawn again when the head moves |
| `ui_labels.cpp` | Tells the script where the buttons are |
| `room.py`, `adb` | A made-up room, the headset's screen as the scanner receives it, and the real scanner behind a stand-in for adb |
| `feed.py` | Flaws of the camera picture; measures them in recordings |
| `view.py` | Live pictures and videos |
| `cost.py` | For `--profile` |
| `test.py` | The tests |

Changes to the app itself are small: `client/utils/pc_property.h` reads Android's system properties, or files when not on Android. The rest is behind `WIVRN_SIM`, which only `WIVRN_BUILD_SIM` sets; the Quest build doesn't contain it.

To change Monado: edit `build-sim/monado`, then

```sh
(cd build-sim/monado && git diff) > tools/sim/monado.patch
echo "$(cat monado-rev) $(sha256sum < tools/sim/monado.patch)" > build-sim/monado.stamp
tools/sim/build.sh
```

## What is not real

| Made up | How |
|---|---|
| Passthrough | Monado has none here. It accepts it and draws nothing; the picture keeps how much of the real room would show |
| Real room | Drawn by `room.py`, only where a scanner or a person needs to see it |
| Video from the server | Uncompressed, one size, 30 a second, no encryption or pairing, no sound |
| Tracking | Exact. The scanner gets the true head positions |
| adb | Log lines, screen recording and system properties go through files |
| Menu | `click` and `show` tell the app to press or scroll to an item, without aiming: the item's own code runs, a third less time per test. `box_marking` points with the controller, as a person does; `--point` makes every test do that. Use it after changes to the menus or the pointer |

Monado is changed in four more ways: it counts the app's frames and the positions it received, for the test script; it accepts passthrough without flags, as the Quest does; it keeps the last picture when the app skips a frame, as the Quest does; and its field of view is that of a Quest 2.

This can't tell you anything about comfort, speed or heat on the Quest, its graphics driver and video decoder, real cameras, real tracking errors, the boundary, or the connection to a real server. Something that works here still has to be tried on the headset.

## Camera picture with flaws

`test.py --camera clean,real,bad --runs 3` records the made-up room with the real scanner, saves it, moves the room, runs Find my room, and prints the errors. The feature tests always use `clean`. Flaws can be switched one by one: `clean+noise`, `real-warp`.

| Flaw | |
|---|---|
| `tone`, `plain` | brightness curve of the feed; walls with little pattern, as at home |
| `blur`, `motion` | unsharp lens and exposure time; the head turns faster |
| `noise`, `compression` | grain, new for each picture; the encoder settings of the real recorder |
| `repeats` | camera at 30 a second in a video at 45: every third picture is an old one, turned to the new head position |
| `jitter`, `warp` | picture early or late, typically by 2.4 ms; directions off, typically by 0.15 degrees, slowly changing |
| `dim`, `fast` | only in `bad`: dark room, and turns twice as fast |

`feed.py <scan folder>` measures a feed. `real` was set so that this gives about the same as six recordings of a Quest 2:

| | Quest 2 | `real` |
|---|---|---|
| Brightness, darkest 1 % / middle / brightest 1 % | 23 / 81 / 227 | 28 / 108 / 203 |
| Grain, dark to bright | 0.8-1.3, 0.6-0.8, 0.5-0.7, 0.6-0.9 | 0.9, 0.8, 0.8 |
| Likeness of grain 1, 2, 3 pixels apart | 0.4-0.7, -0.1-0.4, 0-0.2 | 0.6, 0.1, -0.1 |
| Finest detail, head calm / turning | -25 to -53 / -54 to -60 dB | -49 / -54 dB |
| Misfit of recognised details | 2.5 px | 2.4 px |

It does not match everywhere: the made-up room has a brighter middle and less contrast, and its bright parts are a little too grainy. `jitter` and `warp` can't be measured separately in recordings: together they were set to the misfit, so their split is a guess.

Results of 2026-12-26, seed 1, error against the made-up surfaces:

| Picture | Runs | Half of the points within | 9 of 10 within | Area | Misfit | Box after Find my room |
|---|---|---|---|---|---|---|
| `clean` | 2 | 7 mm | 24 mm | 36 m2 | 0.4 px | 0.6-0.8 mm off |
| `real` | 2 | 16-17 mm | 57-58 mm | 15 m2 | 2.4 px | 8-9 mm |
| `bad` | 1 | 14 mm | 49 mm | 8 m2 | 2.9 px | 13 mm |
| `clean+warp` | 1 | 32 mm | 104 mm | 49 m2 | 2.2 px | 8 mm |
| `clean+plain` | 1 | 13 mm | 37 mm | 14 m2 | 1.0 px | 0.7 mm |
| `clean+jitter` | 1 | 11 mm | 32 mm | 39 m2 | 0.7 px | 0.8 mm |
| `clean+repeats` | 1 | 8 mm | 25 mm | 37 m2 | 0.5 px | 1.1 mm |
| `clean+` blur, noise, tone, compression or motion | 1 each | 7 mm | 24 mm | 35-39 m2 | 0.4-0.5 px | 0.4-0.7 mm |

The warp hurts most, by far, and it is also the least certain number here. `bad` looks better than `real` only because the scanner gives up on most surfaces: look at the area. `dim` and `fast` were not tried alone. **These numbers compare flaws with each other. They say nothing about the accuracy in a real room.**

The flaws repeat exactly with the same `--seed`, but the app and the scanner run in real time, so results differ a little between runs. The number of pictures a second is part of the result: compare only runs with about 30 or more, on a quiet PC, one at a time. Three at once gave 12 to 14 a second, and 2 of 6 of those runs did not finish.

## When something goes wrong

- **No picture from the headset, or Monado stopped**: `monado.log`. Try `vulkaninfo --summary`.
- **The app stopped**: end of `app.log`; look for `Caught exception`.
- **"no ... on screen"**: the label of a button changed, or another page is open. The message lists what is there, `failed.png` shows it.
- **`unshare` not permitted**: the system doesn't allow user namespaces.
- **Tests fail only sometimes**: the PC is busy. Use a smaller `-j`.
- **Start over**: delete `build-sim/`. Nothing else is stored, except videos.
