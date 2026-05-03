#!/usr/bin/env bash
set -euo pipefail

# Always run from the repository root (the folder this script is in).
SCRIPT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "$SCRIPT_DIR"

echo "[1/3] Configuring CMake"
cmake -B build

echo "[2/3] Building chat-app (Debug)"
cmake --build build --target chat-app -j --config Debug

echo "[3/3] Running chat-app"
if [[ -x "./build/chat-app" ]]; then
	./build/chat-app
elif [[ -x "./build/Debug/chat-app" ]]; then
	./build/Debug/chat-app
else
	echo "ERROR: chat-app executable not found in ./build or ./build/Debug."
	exit 1
fi

echo
echo "Success."
