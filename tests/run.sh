#!/bin/sh
set -eu
cd "$(dirname "$0")"
: "${ARDUINOJSON_SRC:?Set ARDUINOJSON_SRC to the absolute path to ArduinoJson 7 src}"
for h in Packet.h Soil.h; do cmp "../SoilNode/$h" "../GatewayPacket/$h"; done
bin=$(mktemp)
trap 'rm -f "$bin"' EXIT
g++ -std=c++17 -Wall -Wextra -Imock -I"$ARDUINOJSON_SRC" node.cpp gateway.cpp -o "$bin"
"$bin"
g++ -std=c++17 -Wall -Wextra -Imock uv_off.cpp -o "$bin"
"$bin"
echo 'PASS: UV disabled, 80-byte frame'
sh radio/run.sh
node dashboard.js
