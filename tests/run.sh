#!/bin/sh
# Build and run the host tests. The headers under test have no ESPHome
# dependency; needs g++ (C++17).
set -e
here=$(cd "$(dirname "$0")" && pwd)
out=$(mktemp)
trap 'rm -f "$out"' EXIT
build() { g++ -std=c++17 -Wall -Wextra -Werror -O1 "$@" -o "$out"; "$out"; }
build "$here/test_media_knob.cpp"
build "$here/test_drv2605.cpp"
build "$here/test_knob_pcnt.cpp"
