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
find_quest() { adb devices | awk '$1 ~ /^192\.0\.2\.10:/ && $2=="device" {print $1; exit}'; }
quest=$(find_quest)
[ -n "$quest" ] || { "$HOME/scripts/quest-adb-connect.sh"; quest=$(find_quest); }
[ -n "$quest" ] || { echo "Can't reach the headset. Turn it on and try again."; exit 1; }

if [ "$1" = remove ]; then exec adb -s "$quest" uninstall "$app"; fi

set -e
adb -s "$quest" install -r "$here/build/outputs/apk/release/wivrn-piano-box-release.apk"
adb -s "$quest" shell pm grant "$app" android.permission.RECORD_AUDIO || true

# Teach the script that starts VR about the new app
src=$HOME/scripts/wivrn-quest-watch.sh dst=$HOME/.local/bin/wivrn-quest-watch
if ! cmp -s "$src" "$dst"; then
    install -m 755 "$src" "$dst.new" && mv "$dst.new" "$dst"
    systemctl --user restart wivrn-quest-watch.service
fi
echo "Installed. On the headset: Library > Unknown sources > WiVRn Piano."
echo "First time: open it, then run: $here/install-piano.sh pair"
