#!/bin/bash
# Build the "WiVRn Piano" Quest app. Output: build/outputs/apk/release/*.apk
# Needs: Android SDK in ~/Android/Sdk (NDK 29.0.14206865, cmake 3.31.5, platform 34),
#        JDK 21, rsvg-convert, glslang, gettext, and KTX tools in ~/.local/share/ktx-tools.
# ks.keystore + gradle.properties hold the signing key. Keep them: an update signed with
# a different key can only be installed after uninstalling the app (settings are lost).
set -e
cd "$(dirname "$0")"
export ANDROID_HOME=${ANDROID_HOME:-$HOME/Android/Sdk}
export JAVA_HOME=${JAVA_HOME:-/usr/lib/jvm/java-21-openjdk}
export PATH=$HOME/.local/share/ktx-tools/bin:$PATH
if [ ! -f ks.keystore ]; then
    pw=$(head -c 24 /dev/urandom | base64 | tr -dc a-zA-Z0-9)
    "$JAVA_HOME/bin/keytool" -genkeypair -keystore ks.keystore -alias default_key -keyalg RSA \
        -keysize 2048 -validity 10000 -storepass "$pw" -keypass "$pw" -dname "CN=wivrn-piano-box"
    (umask 077; echo "signingKeyPassword=$pw" > gradle.properties)
fi
# Stay out of the way: 12 of 16 CPU threads (dark: at most 80%) at idle priority. FULL_SPEED=1 uses the whole CPU.
limit=()
if [ -z "$FULL_SPEED" ]; then
    export CMAKE_BUILD_PARALLEL_LEVEL=12
    limit=(systemd-run --user --scope --quiet --collect -p CPUQuota=1200% -p CPUWeight=idle -p IOWeight=1 -p MemoryHigh=10G
           taskset -c 2-7,10-15 chrt --idle 0 ionice -c 3)
fi
exec "${limit[@]}" ./gradlew --no-daemon -Psuffix=.pianobox -Pwivrn_app_name="WiVRn Piano" \
    -Pwivrn_version="26.11-piano${PIANO_REV:-1}" -Pwivrn_versionCode="${PIANO_REV:-1}" \
    assembleRelease "$@"
