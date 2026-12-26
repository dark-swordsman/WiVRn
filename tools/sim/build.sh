#!/bin/bash
# Build everything for the simulated headset into build-sim/. Nothing is installed on the system.
# Needs: KTX tools in ~/.local/share/ktx-tools (as for build-piano.sh), the usual compilers, NVIDIA or Mesa Vulkan driver.
set -e
cd "$(dirname "$0")/../.."
root=$PWD out=$PWD/build-sim ktx=${KTX_TOOLS:-$HOME/.local/share/ktx-tools}
export PATH=$ktx/bin:$PATH
jobs=${JOBS:-8}
mkdir -p "$out"
if [ ! -f "$out/prefix/share/eigen3/cmake/Eigen3Config.cmake" ]; then
    rm -rf "$out/eigen"; mkdir "$out/eigen"
    curl -fsSL https://gitlab.com/libeigen/eigen/-/archive/3.4.0/eigen-3.4.0.tar.gz | tar xz -C "$out/eigen" --strip-components=1
    cmake -S "$out/eigen" -B "$out/eigen/b" -DCMAKE_INSTALL_PREFIX="$out/prefix" -DBUILD_TESTING=OFF -DEIGEN_BUILD_DOC=OFF > /dev/null
    cmake --install "$out/eigen/b" > /dev/null
fi
# ccache, if it is there: a second copy of the source then builds in a fraction of the time
launcher=()
if command -v ccache > /dev/null; then launcher=(-DCMAKE_C_COMPILER_LAUNCHER=ccache -DCMAKE_CXX_COMPILER_LAUNCHER=ccache); fi
rev=$(cat monado-rev)
[ -d "$out/monado" ] || git clone -q --filter=blob:none https://gitlab.freedesktop.org/monado/monado.git "$out/monado"
if [ "$(cat "$out/monado.stamp" 2>/dev/null)" != "$rev $(sha256sum < tools/sim/monado.patch)" ]; then
    git -C "$out/monado" cat-file -e "$rev" 2>/dev/null || git -C "$out/monado" fetch -q
    git -C "$out/monado" checkout -q -f "$rev"
    git -C "$out/monado" apply "$root/tools/sim/monado.patch"
    echo "$rev $(sha256sum < tools/sim/monado.patch)" > "$out/monado.stamp"
fi
if [ ! -f "$out/monado-build/build.ninja" ]; then
    cmake -S "$out/monado" -B "$out/monado-build" -G Ninja "${launcher[@]}" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH="$out/prefix" \
        -DBUILD_TESTING=OFF -DXRT_FEATURE_OPENXR_LAYER_FB_PASSTHROUGH=ON -DXRT_FEATURE_OPENXR_LAYER_FB_ALPHA_BLEND=ON \
        -DXRT_FEATURE_STEAMVR_PLUGIN=OFF -DXRT_FEATURE_OPENVR=OFF -DXRT_BUILD_DRIVER_STEAMVR_LIGHTHOUSE=OFF -DXRT_HAVE_OPENCV=OFF \
        -DXRT_MODULE_MONADO_GUI=OFF -DXRT_HAVE_SYSTEMD=OFF -DXRT_FEATURE_SERVICE_SYSTEMD=OFF -DXRT_INSTALL_SYSTEMD_UNIT_FILES=OFF
fi
if [ ! -f "$out/client/build.ninja" ]; then
    cmake -S . -B "$out/client" -G Ninja "${launcher[@]}" -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_PREFIX_PATH="$ktx" \
        -DCMAKE_CXX_FLAGS="-isystem $ktx/include" -DCMAKE_EXE_LINKER_FLAGS="-L$ktx/lib -Wl,-rpath,$ktx/lib" \
        -DWIVRN_BUILD_SIM=ON -DWIVRN_BUILD_CLIENT=ON -DWIVRN_BUILD_SERVER=OFF -DWIVRN_BUILD_SERVER_LIBRARY=OFF \
        -DWIVRN_BUILD_WIVRNCTL=OFF -DWIVRN_USE_SYSTEM_BOOST=OFF -DWIVRN_USE_V4L2=OFF
fi
nice -n 19 ninja -C "$out/monado-build" -j "$jobs" monado-service openxr_monado monado
nice -n 19 ninja -C "$out/client" -j "$jobs" wivrn fake_server
