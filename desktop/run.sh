#!/bin/sh
set -eu
cd "$(dirname "$0")/.."
mkdir -p build
if [ ! -x build/lapis-render ] || [ -n "$(find desktop/renderer.cpp engine/cpp -newer build/lapis-render -print -quit)" ]; then
    "${CXX:-g++}" -std=c++20 -O1 -Iengine/cpp/include desktop/renderer.cpp \
        engine/cpp/src/dom.cpp engine/cpp/src/dom_parser.cpp engine/cpp/src/html_tokenizer.cpp \
        engine/cpp/src/css/css_engine.cpp engine/cpp/src/layout/layout_engine.cpp \
        engine/cpp/src/render/display_list.cpp -o build/lapis-render
fi
exec python3 desktop/browser.py "$@"
