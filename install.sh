#!/bin/sh
# TMP | Terminal Music Player - installer for Linux (Bash, Fish, and other shells)
set -eu

say() { printf '%s\n' "$*"; }
fail() { printf 'TMP installer: %s\n' "$*" >&2; exit 1; }
has() { command -v "$1" >/dev/null 2>&1; }

[ "$(uname -s)" = Linux ] || fail 'Linux is required.'
[ "$(id -u)" -ne 0 ] || fail 'Run this as your normal user, without sudo.'
[ -n "${HOME:-}" ] || fail 'HOME is not set.'

source_dir=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd -P)
[ -f "$source_dir/Makefile" ] && [ -f "$source_dir/src/tmp.h" ] ||
    fail 'Source files not found. Run sh TMP/install.sh after cloning the repo.'

core_ready() {
    has cc && has make && has pkg-config && has ffmpeg && has ffprobe && has mpv &&
        pkg-config --exists libcurl json-c libpng libjpeg openssl
}

# Install missing dependencies automatically on Arch. The system package manager
# may ask for your password and confirmation; no system changes are made otherwise.
if has pacman && { ! core_ready || ! has cava || ! has pactl; }; then
    has sudo || fail 'Missing dependencies. Install them with pacman as an administrator.'
    say 'Installing required packages and optional visualizer tools (Arch Linux)...'
    sudo pacman -S --needed base-devel pkgconf git curl json-c libpng libjpeg-turbo openssl ffmpeg mpv cava libpulse
fi

if ! core_ready; then
    fail 'Missing dependencies. See README.md: install a C compiler, make, pkg-config, libcurl, json-c, libpng, libjpeg, OpenSSL, ffmpeg and mpv.'
fi
if ! has cava || ! has pactl; then
    say 'Note: cava/pactl were not found. TMP will work, but the audio visualizer may be unavailable.'
fi

jobs=$(getconf _NPROCESSORS_ONLN 2>/dev/null || printf '2')
case "$jobs" in ''|*[!0-9]*) jobs=2 ;; esac
[ "$jobs" -ge 1 ] || jobs=2
[ "$jobs" -le 4 ] || jobs=4

say 'Building TMP...'
make -C "$source_dir" -j "$jobs"
say 'Checking TMP...'
make -C "$source_dir" test
say 'Installing TMP to ~/.local/bin/tmp...'
make -C "$source_dir" install "PREFIX=$HOME/.local"

# Keep the executable available in new terminal sessions, without changing
# which shell the user runs or overwriting existing shell settings.
if [ -f "$HOME/.bashrc" ] && ! grep -Fq '# TMP local binary directory' "$HOME/.bashrc"; then
    cat >> "$HOME/.bashrc" <<'BASHRC'

# TMP local binary directory
case ":$PATH:" in
    *":$HOME/.local/bin:"*) ;;
    *) export PATH="$HOME/.local/bin:$PATH" ;;
esac
BASHRC
fi

if has fish; then
    if ! fish -c 'fish_add_path -U "$HOME/.local/bin"' >/dev/null 2>&1; then
        say 'Note: in Fish, run: fish_add_path -U ~/.local/bin'
    fi
fi

say ''
say 'TMP installed successfully.'
say "Run it now with: $HOME/.local/bin/tmp"
say 'In a new Bash or Fish terminal, run: tmp'
