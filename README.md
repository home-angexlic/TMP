<div align="center">

# TMP | Terminal Music Player

**Your music, right in the terminal.**

A lightweight, keyboard-first music player written in C. Listen to local files or your Navidrome library with synchronized lyrics, album artwork, and a live audio visualizer — all in a clean, borderless interface that follows your terminal theme.

<img src="assets/look.gif" alt="TMP terminal music player interface demo" width="800">

</div>

## Features

| | |
| --- | --- |
| **Local music** | Scan `~/Music` recursively, or choose another folder with `TMP_MUSIC`. |
| **Navidrome** | Connect to a Subsonic-compatible music server and stream your library. |
| **Lyrics** | Display synchronized lyrics from LRC files, embedded metadata, Navidrome, or LRCLIB. |
| **Album artwork** | Show embedded or folder images using Kitty graphics, with a half-block fallback. |
| **Audio visualizer** | Five rows of Cava bars captured from your audio-output monitor. |
| **Library navigation** | Live multiword search, left-side scrollbar, and smooth scrolling. |
| **Playback controls** | Play, pause, seek, volume, song history, and shuffle without early repeats. |
| **Theme-friendly UI** | Named ANSI colors, no borders, and no painted background. |
| **Personal settings** | Optional configuration stored in `~/.config/tmp/config.json`. |

**Supported local formats:** MP3, FLAC, OGG, OPUS, M4A, AAC, WAV, and WMA.

## Installation

### Arch Linux

Install the build tools and dependencies:

```bash
sudo pacman -S --needed base-devel pkgconf git curl json-c libpng libjpeg-turbo openssl ffmpeg mpv cava libpulse
```

If you use PipeWire, make sure `pipewire-pulse` is installed and running so the visualizer can monitor your audio output.

Clone TMP and build it:

```bash
git clone https://github.com/home-angexlic/TMP.git
cd TMP
make -j"$(nproc)"
make test
make install
```

The executable is installed to `~/.local/bin/tmp`. Make sure that folder is in your Bash `PATH`:

```bash
echo 'export PATH="$HOME/.local/bin:$PATH"' >> ~/.bashrc
source ~/.bashrc
```

Launch TMP:

```bash
tmp
```

### Other Linux distributions

You need a C17 compiler, `make`, `pkg-config`, the development libraries for `libcurl`, `json-c`, `libpng`, `libjpeg`, and OpenSSL (`libcrypto`), plus `ffmpeg` and `mpv`. Install `cava` and `pactl` for the optional visualizer.

Then build and install with:

```bash
make -j"$(nproc)"
make test
make install
```

## Usage

TMP starts with a small source menu. Choose **Local files** or **Navidrome**.

**Local files:** The player scans `~/Music` by default. To use a different directory:

```bash
TMP_MUSIC="$HOME/path/to/music" tmp
```

**Navidrome:** Enter your server URL, username, and password. TMP remembers a salted Subsonic authentication token for future sessions; your password is not saved.

You can also see a quick command reference with:

```bash
tmp --help
```

## Configuration

TMP automatically creates `~/.config/tmp/config.json` the first time you open it. You can edit it with any text editor:

```bash
nano ~/.config/tmp/config.json
```

Default settings:

```json
{
  "music_directory": "~/Music",
  "show_artwork": true,
  "show_lyrics": true,
  "show_visualizer": true,
  "scroll_delay_ms": 100
}
```

- **music_directory:** Local music library path. `TMP_MUSIC` still takes precedence if set.
- **show_artwork:** Show album artwork on the right.
- **show_lyrics:** Display synced/plain lyrics and enable lyric lookup.
- **show_visualizer:** Run Cava and show the visualizer (set to `false` if you don't use it).
- **scroll_delay_ms:** Minimum delay between navigation steps, from 0 to 1000 ms. Higher values slow scrolling.

Restart TMP after editing the config. `XDG_CONFIG_HOME` is supported: when set, the path becomes `$XDG_CONFIG_HOME/tmp/config.json`. Invalid or missing settings use built-in defaults.

## Keybindings

| Key | Action |
| :--- | :--- |
| `↑` / `↓` | Select the previous / next song (wraps around) |
| Mouse wheel | Scroll through the library |
| `Enter` | Play the selected song |
| `Space` | Pause or resume |
| `←` / `→` | Seek backward / forward by 5 seconds |
| `<` / `,` | Lower volume by 5% |
| `>` / `.` | Raise volume by 5% (up to 130%) |
| `x` | Toggle shuffle |
| `n` / `p` | Next / previous track |
| `/` | Search titles, artists, and albums |
| `Enter` in search | Keep the current filter |
| `Esc` in search | Clear the filter |
| `q` | Quit |

Search matches **every word** you type. When a filter is active, next/previous and shuffle use only the visible tracks. Shuffle plays through the available songs before starting a new randomized cycle. Pressing `p` after more than three seconds restarts the current song.

## How it works

TMP uses **C17** and POSIX threads, with `mpv` as its playback engine over a local JSON IPC socket. `ffprobe` reads track metadata, `ffmpeg` extracts embedded artwork, and Cava reads from the speaker/output monitor rather than the microphone. Other apps playing on the same output can also appear in the visualizer.

Album artwork is displayed through the Kitty graphics protocol when supported; other terminals use colored half-block characters. Native Sixel output is not currently implemented.

The interface uses your terminal's colors and supports transparency. You can optionally customize its behavior using the config file.

### Saved data

| File | Purpose |
| :--- | :--- |
| `~/.config/tmp/config.json` | Optional music directory, UI visibility, and scrolling preferences |
| `~/.tmp-state.json` | Last music source, volume, and shuffle setting |
| `~/.tmp-login.json` | Navidrome URL, username, salt, and token (permissions `0600`) |

TMP never saves the Navidrome password. Missing lyrics may be requested from [LRCLIB](https://lrclib.net/), and Navidrome streams are fetched from the server you enter.

### Project structure

```text
.
├── assets/
│   └── look.gif
├── src/
│   ├── app.c       # Application state, input, and shuffle
│   ├── art.c       # Album artwork
│   ├── cava.c      # Audio-output visualizer
│   ├── config.c    # XDG user configuration
│   ├── library.c   # Local music scanning
│   ├── lyrics.c    # Lyrics and synchronization
│   ├── main.c      # Terminal lifecycle and event loop
│   ├── mpv.c       # Playback via mpv IPC
│   ├── nav.c       # Navidrome and Subsonic API
│   ├── tmp.h       # Shared types and declarations
│   ├── ui.c        # Terminal rendering
│   └── util.c      # Utility functions
├── Makefile
└── README.md
```

## Troubleshooting

**No songs appear?** Check the configured `music_directory` or specify `TMP_MUSIC`.

**Visualizer shows nothing?** Make sure `cava`, `pactl`, and your PulseAudio-compatible audio service are working. You can inspect available sources with `pactl list short sources`.

**Artwork looks wrong?** Use `TMP_NO_KITTY=1 tmp` to switch to the Unicode fallback.

**Need to uninstall?** From the project directory, run `make uninstall`.

## License

MIT — see [LICENSE](LICENSE).
