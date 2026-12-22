#!/bin/bash
# The macOS platform tests: runtime/src/mac/win32.cpp. No game, no graphics card. usage: bash tests/macos/run.sh
# Run it after every change to runtime/src/mac (docs/MACOS.md).
set -e; cd "$(dirname "$0")/../.."; CXX=${CXX:-/usr/local/opt/llvm/bin/clang++}; W=build/tests/macos; mkdir -p $W
$CXX -std=c++20 -O2 -march=x86-64-v3 -mmacosx-version-min=14.4 -Iruntime/include -Iruntime/src/mac/include -Wall -Wno-unused -Wno-missing-braces \
    tests/macos/test_win32.cpp runtime/src/mac/win32.cpp -framework CoreFoundation -o $W/test_win32
$W/test_win32
