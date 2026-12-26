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
| `-j 4` | how many tests at the same time (3). Each starts its own headset |
| `--record` | videos of what the headset shows and of the room from outside, in a new folder in `/data/Videos/WiVRn-Piano-sim` (`--videos` for another place) |
| `--live FOLDER` | keeps `first-person.jpg` and `external.jpg` up to date there. The file `rate` next to that folder says how many a second, 1 to 30. Without the option: `~/.local/state/work-view/live`, if that exists; `--live off` for none. With `--camera` only when asked for: it halves the number of camera pictures a second |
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
    p = h.picture(); x, y = p.at([0, 1.2, -2]); p.eye(0)[int(y), int(x)]       # what is seen at a point of the room; alpha 0 = real room
```

## Parts

| | |
|---|---|
| `tools/sim/build.sh`, `monado.patch` | Builds the app with `-DWIVRN_BUILD_SIM=ON`, and Monado with its "remote" headset, which takes positions and buttons over the network |
| `headset.py` | Starts everything, moves, points and clicks, takes pictures |
| `fake_server.cpp` | Stands in for the WiVRn server: a made-up world, as uncompressed video |
| `ui_labels.cpp` | Tells the script where the buttons are |
| `room.py`, `adb` | A made-up room, the headset's screen as the scanner receives it, and the real scanner behind a stand-in for adb |
| `feed.py` | Flaws of the camera picture; measures them in recordings |
| `view.py` | Live pictures and videos |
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
| Menu | Clicks go through the pointer of the controller, but the script knows where the buttons are |

Monado is changed in three more ways: it accepts passthrough without flags, as the Quest does; it keeps the last picture when the app skips a frame, as the Quest does; and its field of view is that of a Quest 2.

This can't tell you anything about comfort, speed or heat on the Quest, its graphics driver and video decoder, real cameras, real tracking errors, the boundary, or the connection to a real server. Something that works here still has to be tried on the headset.

@CAMERA@
## When something goes wrong

- **No picture from the headset, or Monado stopped**: `monado.log`. Try `vulkaninfo --summary`.
- **The app stopped**: end of `app.log`; look for `Caught exception`.
- **"no ... on screen"**: the label of a button changed, or another page is open. The message lists what is there, `failed.png` shows it.
- **`unshare` not permitted**: the system doesn't allow user namespaces.
- **Tests fail only sometimes**: the PC is busy. Use a smaller `-j`.
- **Start over**: delete `build-sim/`. Nothing else is stored, except videos.
