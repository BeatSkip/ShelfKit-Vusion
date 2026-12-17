#!/usr/bin/env sh
# Set up ShelfKit on Linux or macOS and check everything it needs.
# Creates .venv with the server's packages (and repairs it when its Python is gone, for
# example after copying the folder from another computer), then lists which tools for
# building and flashing firmware are installed.
#   sh setup.sh              check, and say how to get what is missing
#   sh setup.sh --install    also install what can be installed automatically
set -e
case "$(uname -s)" in
    MINGW*|MSYS*|CYGWIN*) echo "On Windows, run setup.cmd instead." >&2; exit 1 ;;
esac
ROOT="$(cd "$(dirname "$0")" && pwd)"
VENV="$ROOT/.venv"
REQ="$ROOT/ShelfKit-Server/requirements.txt"
STAMP="$VENV/.requirements.txt"
NEED='import sys; sys.exit(sys.version_info < (3, 10))'

if ! "$VENV/bin/python" -c "$NEED" >/dev/null 2>&1; then
    [ -e "$VENV" ] && echo "The Python in .venv does not work on this computer. Making .venv again ..."
    python3 -c "$NEED" >/dev/null 2>&1 || { echo "Python 3.10 or newer not found. Install it first." >&2; exit 1; }
    echo "Creating virtual environment in .venv ..."
    python3 -m venv --clear "$VENV" || { echo "Could not create .venv (on Debian/Raspberry Pi OS: sudo apt install python3-venv)." >&2; exit 1; }
fi

if ! cmp -s "$REQ" "$STAMP"; then
    echo "Installing server requirements ..."
    "$VENV/bin/python" -m pip install --upgrade pip >/dev/null
    "$VENV/bin/python" -m pip install -r "$REQ"
    cp "$REQ" "$STAMP"
fi

# Claude Code looks for skills in .claude/skills; the real ones are in .agents/skills
if [ ! -e "$ROOT/.claude/skills" ]; then
    mkdir -p "$ROOT/.claude"
    ln -s ../.agents/skills "$ROOT/.claude/skills"
fi

exec "$VENV/bin/python" "$ROOT/ShelfKit-Firmware/tooling/check-setup.py" "$@"
