#!/bin/sh
set -eu
cd "$(dirname "$0")"
: "${ARDUINOJSON_SRC:?Set ARDUINOJSON_SRC to the absolute path to ArduinoJson 7 src}"
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
g++ -std=c++17 -Wall -Wextra -Imock -I../../GatewayPacket -I"$ARDUINOJSON_SRC" replay.cpp -o "$bin"
"$bin"
