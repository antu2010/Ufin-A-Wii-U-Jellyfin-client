#!/bin/bash
# Syntax / type check of src/main.cpp on the host: no devkitPro needed. main.cpp is the part of Ufin that only builds for the Wii U (it
# pulls in wut: vpad, coreinit, whb, gx2); the headers in wut_stubs/ declare just the handful of symbols it uses, so a typo, a wrong
# name or a type error in main.cpp shows up here in seconds instead of in a real build. It does not link or run anything.
set -e
HERE="$(cd "$(dirname "$0")" && pwd)"
SRC="$HERE/../../src"
g++ -std=c++17 -fsyntax-only -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers \
    -I"$HERE/stubs" -I"$HERE/wut_stubs" -I"$SRC" -I"$SRC/vendor" -I"$SRC/vendor/imgui" "$SRC/main.cpp"
echo "main.cpp: no errors"
