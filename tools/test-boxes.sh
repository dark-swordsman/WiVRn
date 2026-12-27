#!/bin/bash
# Tests of our own logic, without a headset: box geometry, boxes and layouts, automatic search, longest recording, room warnings, editing by pointing, the list of all objects.
# Needs g++, glm and the simdjson sources. SIMDJSON can point to them; a finished build has them already.
set -e
cd "$(dirname "$0")/.."
SIMDJSON=${SIMDJSON:-$(ls -d .cxx/*/*/*/_deps/simdjson-src build*/_deps/simdjson-src 2>/dev/null | head -1)}
[ -d "$SIMDJSON/singleheader" ] || { echo "simdjson not found: build the app once, or set SIMDJSON"; exit 1; }
out=${TEST_OUTPUT:-build/tests}; mkdir -p "$out"
[ -f "$out/simdjson.o" ] || g++ -O2 -std=c++20 -c "$SIMDJSON/singleheader/simdjson.cpp" -o "$out/simdjson.o"
flags=(-O2 -std=c++20 -Wall -Wno-sign-compare -Iclient -I"$SIMDJSON/singleheader")
g++ "${flags[@]}" tools/passthrough_box_test.cpp -o "$out/geometry" & a=$!
g++ "${flags[@]}" tools/recording_limit_test.cpp -o "$out/recording_limit" & d=$!
g++ "${flags[@]}" tools/auto_find_test.cpp -o "$out/auto_find" & b=$!
g++ "${flags[@]}" tools/box_set_test.cpp client/box_set.cpp client/utils/json_string.cpp "$out/simdjson.o" -o "$out/box_set" & c=$!
g++ "${flags[@]}" tools/room_guard_test.cpp client/room_guard.cpp client/box_set.cpp client/utils/json_string.cpp "$out/simdjson.o" -o "$out/room_guard" & e=$!
g++ "${flags[@]}" tools/room_edit_test.cpp -o "$out/room_edit" & f=$!
g++ "${flags[@]}" tools/room_objects_test.cpp client/room_objects.cpp client/room_guard.cpp client/box_set.cpp client/utils/json_string.cpp "$out/simdjson.o" -o "$out/room_objects" & g=$!
wait $a; wait $b; wait $c; wait $d; wait $e; wait $f; wait $g
for t in geometry auto_find box_set recording_limit room_guard room_edit room_objects; do echo "$t:"; "$out/$t"; done
