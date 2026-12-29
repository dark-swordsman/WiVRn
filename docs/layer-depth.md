# Layer depth: windows and the game hide each other by distance

Normally the server paints the windows of other programs (WayVR and so on) over the game, one after another. With this, whatever is nearer is in front, for every pixel: windows that cross or are slanted, and people or hands of the game in front of a window. Off by default, and then WiVRn's own shader runs unchanged.

**State (2026-12-29):** built and tested in simulation. Not tried on a headset or with a real game yet.

## Switch it

`layer-depth.json` next to the server's `config.json` (flatpak: `~/.var/app/io.github.wivrn.wivrn/config/wivrn/`, otherwise `~/.config/wivrn/`). The server looks at it twice a second, so changes count at once. Without the file, everything is off. A file with a mistake changes nothing and is named in the log.

    {"overlays": true, "game": "estimate"}

| Field | Values | Meaning |
|---|---|---|
| `overlays` | `false`, `true` | Windows hide each other by distance |
| `game` | `"off"` | The game never hides a window |
| | `"exact"` | It does if it sends its distances (some programs do; VRChat doesn't) |
| | `"estimate"` | As exact, and otherwise the distance is worked out from the difference between the two eyes |
| `tolerance` | 0.01 | Metres. Windows closer together than this keep the order of the programs |
| `sure` | 0.6 | 0.01 to 1. How sure the estimate must be to hide a window. Higher: windows are wrongly cut less often, but show through things more often |
| `shrink` | 8 | 4 to 16. The estimate works on a picture this many times smaller |
| `show` | `false` | Shows the distance instead of the game: bright is near, black is unknown |

A program can say what may hide its window with a tiny `colorBias.a` in `XrCompositionLayerColorScaleBiasKHR`: `-0.0001` everything but the game, `-0.0002` nothing. Our WayVR does this for what follows a hand or the head, for its laser, and for windows being edited. For any window: `wayvrctl window-state NAME set hidden_by auto|everything|overlays|nothing`.

## What the estimate can do

Share of a window that is wrong, from `tools/depth/test_depth.py` (made-up worlds with known distances, 1832x1920 per eye):

| Scene | Shows through something nearer | Hidden though nothing is there |
|---|---|---|
| Person at 1.3 m, hand, table, also while the head turns or the person walks | under 1 % | under 1 % |
| Two people at 2.2 and 2.6 m, window at 3.2 m | 26 % | 3 % |
| Person in a room with entirely plain walls | 0 to 3 % | 8 to 10 %, a halo around the person |

- Far things are the weak spot: 3 m away, the eyes differ by a pixel or two. Plain areas get the distance of what surrounds them, which fails where nothing around is known.
- Mirrors, glass, particles and anything that differs between the eyes will be wrong.
- Cost on an RTX 3080 per picture of both eyes: 0.23 ms as before, 0.42 ms with `overlays`, about 1.4 to 1.6 ms with the estimate.
- The cutouts of the headset app (piano, desk) are drawn on the headset over everything. They don't take part.

## How it works

`compositor/scene_depth.cpp` and `shaders/scene_*.comp`: shrink both eyes, `match` (for 64 distances: does the other eye see the same there), `check` (both eyes must agree; the last picture helps where this one is unsure), then `fill` five times (plain areas take over the distance of the same colour nearby). Distances are kept as 1/distance.

`shaders/layer_depth.comp` is `layer.comp` of Monado with a list per pixel: up to 12 windows are sorted, more are merged from the back. `layer_squasher.cpp` picks this shader only if something is switched on and there is something to sort.

## Tests

    ./build-depth.sh squash wivrn-server openxr_wivrn still_game
    python3 tools/depth/test_depth.py -j 4        # the merging alone, about a minute
    python3 tools/depth/run_all.py OUT            # the real server, headset app and WayVR in a sandbox, half a minute

The second one needs the simulator ([simulated-headset.md](simulated-headset.md)) and our WayVR. **WayVR makes a virtual mouse and keyboard that act on the real desktop**, so the sandbox closes off `/dev/uinput` and doesn't start without that. Keep it that way in new tests.
