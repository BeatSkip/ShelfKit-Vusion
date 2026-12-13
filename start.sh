#!/usr/bin/env sh
# Start the ShelfKit server on Linux or macOS.
# On first run (and whenever requirements.txt changes) this creates .venv and installs
# the server's packages into it. Any arguments go to shelfkit-server.py, for example:
#   ./start.sh hub=/dev/ttyUSB0
#   ./start.sh hub=/dev/ttyAMA0 --gpio-reset 17 --gpio-boot 27
#   ./start.sh --list
set -e
ROOT="$(cd "$(dirname "$0")" && pwd)"
VENV="$ROOT/.venv"
REQ="$ROOT/ShelfKit-Server/requirements.txt"
STAMP="$VENV/.requirements.txt"

if [ ! -x "$VENV/bin/python" ]; then
    command -v python3 >/dev/null 2>&1 || { echo "python3 not found. Install Python 3 first." >&2; exit 1; }
    echo "Creating virtual environment in .venv ..."
    python3 -m venv "$VENV" || { echo "Could not create .venv (on Debian/Raspberry Pi OS: sudo apt install python3-venv)." >&2; exit 1; }
fi

if ! cmp -s "$REQ" "$STAMP"; then
    echo "Installing server requirements ..."
    "$VENV/bin/python" -m pip install --upgrade pip >/dev/null
    "$VENV/bin/python" -m pip install -r "$REQ"
    cp "$REQ" "$STAMP"
fi

exec "$VENV/bin/python" "$ROOT/ShelfKit-Server/shelfkit-server.py" "$@"
