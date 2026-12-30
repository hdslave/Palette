#!/bin/sh
set -eu
mkdir -p build
c++ -std=c++17 tools/title.cpp -framework CoreText -framework CoreGraphics -framework CoreFoundation -o build/title
build/title > art/title.alpha
"${PYTHON:-python3}" -B tools/plate.py
