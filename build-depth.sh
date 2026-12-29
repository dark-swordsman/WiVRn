#!/bin/bash
# Build the server and its OpenXR library on this PC, for tests. Nothing is installed. DEPTH_TOOLS: folder with gdbus-codegen, nlohmann_json and CLI11 if the system lacks them
set -e
cd "$(dirname "$0")"
T=${DEPTH_TOOLS:-$HOME/.cache/room-project/depth-tools/root/usr} E=${EIGEN_PREFIX:-$HOME/Projects/wivrn-piano-sim/build-sim/prefix}
export PATH=$T/bin:$PATH
l=(); if command -v ccache >/dev/null; then l=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache); fi
[ -f build-server/build.ninja ] || cmake -S . -B build-server -G Ninja "${l[@]}" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH="$T;$E" \
    -DGDBUS_CODEGEN="$T/bin/gdbus-codegen" -DWIVRN_BUILD_CLIENT=OFF -DWIVRN_BUILD_SERVER=ON -DWIVRN_BUILD_SERVER_LIBRARY=ON -DWIVRN_BUILD_WIVRNCTL=OFF \
    -DWIVRN_BUILD_TEST=ON -DWIVRN_USE_SYSTEM_BOOST=OFF -DWIVRN_FEATURE_STEAMVR_LIGHTHOUSE=OFF -DWIVRN_OPENXR_MANIFEST_TYPE=absolute -DCMAKE_INSTALL_PREFIX="$PWD/build-server/inst"
ninja -C build-server -j "${JOBS:-8}" "$@"
