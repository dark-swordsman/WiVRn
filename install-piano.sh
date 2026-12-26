#!/bin/bash
# Set up the "WiVRn Piano" Quest app. It installs next to the official WiVRn app.
#   ./install-piano.sh          install or update the app on the headset
#   ./install-piano.sh pair     show the PIN to pair it with this PC (first time only)
#   ./install-piano.sh remove   uninstall it from the headset
# Run it while VR is closed.
app=org.meumeu.wivrn.pianobox
here=$(cd "$(dirname "$0")" && pwd)
wivrnctl() { flatpak run --command=wivrnctl io.github.wivrn.wivrn "$@"; }

if [ "$1" = pair ]; then
    pgrep -x wivrn-server >/dev/null || { echo "Open WiVRn Piano on the headset first, wait about 20 s, then run this again."; exit 1; }
    wivrnctl pair
    exit
fi

if pgrep -x wivrn-server >/dev/null || pgrep -x vrserver >/dev/null; then
    echo "VR is running. Close it first."; exit 1
fi
# The Quest in the adb list (set QUEST_SERIAL to choose one). install-local.sh is optional and not in git: extra steps for one PC
find_quest() { adb devices -l | awk -v want="$QUEST_SERIAL" '$2=="device" && (want ? $1==want : /model:Quest/) {if ($1 ~ /^[0-9.]+:[0-9]+$/) {print $1; found=1; exit} if (!other) other=$1} END {if (!found && other) print other}'; }
local_step() { [ ! -x "$here/install-local.sh" ] || "$here/install-local.sh" "$1"; }
quest=$(find_quest)
[ -n "$quest" ] || { local_step connect; quest=$(find_quest); }
[ -n "$quest" ] || { echo "Can't reach the headset. Turn it on, connect adb and try again."; exit 1; }

if [ "$1" = remove ]; then exec adb -s "$quest" uninstall "$app"; fi

set -e
adb -s "$quest" install -r "$here/build/outputs/apk/release/wivrn-piano-box-release.apk"
adb -s "$quest" shell pm grant "$app" android.permission.RECORD_AUDIO || true

local_step installed
echo "Installed. On the headset: Library > Unknown sources > WiVRn Piano."
echo "First time: open it, then run: $here/install-piano.sh pair"
