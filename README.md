<div align="center">

# TMP | Terminal Music Player

**Local music and Navidrome in your terminal.**

A lightweight C player with synchronized lyrics, album artwork, and a live visualizer.

<img src="assets/look.gif" alt="TMP interface preview" width="800">

</div>

## Install

Choose your Linux distribution. Commands work in Bash and Fish.

### Arch Linux

```sh
sudo pacman -S --needed base-devel git
git clone https://github.com/home-angexlic/TMP.git
cd TMP/packaging/arch
makepkg -si
```

### Fedora

```sh
sudo dnf install -y git rpm-build gcc make pkgconf-pkg-config libcurl-devel json-c-devel libpng-devel libjpeg-turbo-devel openssl-devel
git clone https://github.com/home-angexlic/TMP.git
cd TMP
make rpm
sudo dnf install .rpmbuild/RPMS/*/tmp-terminal-music-player-*.rpm
```

### Debian / Ubuntu

```sh
sudo apt update
sudo apt install -y git build-essential debhelper pkg-config libcurl4-openssl-dev libjson-c-dev libpng-dev libjpeg-dev libssl-dev
git clone https://github.com/home-angexlic/TMP.git
cd TMP
make deb
sudo apt install ../tmp-terminal-music-player_*.deb
```

Launch with **`tmp`**. All three methods install a package managed by your distribution's package manager. Build from your normal account; use `sudo` only for the package manager commands. These packages are built locally from GitHub, not published in the official distribution repositories.

## Features

- Local MP3, FLAC, OGG, OPUS, M4A, AAC, WAV, and WMA files
- Navidrome / Subsonic streaming
- Synced lyrics, artwork, Cava visualizer
- Search, shuffle, playback history, smooth scrolling
- Borderless interface matching your terminal colors

## Controls

| Key | Action |
| --- | --- |
| `↑` / `↓`, mouse wheel | Browse |
| `Enter` | Play |
| `Space` | Pause / resume |
| `←` / `→` | Seek |
| `,` / `.` | Volume |
| `n` / `p` | Next / previous |
| `x` | Shuffle |
| `/` | Search |
| `q` | Quit |

## Configuration

TMP creates `~/.config/tmp/config.json` automatically. You can set your music directory, visibility of artwork/lyrics/visualizer, and scroll speed.

```json
{
  "music_directory": "~/Music",
  "show_artwork": true,
  "show_lyrics": true,
  "show_visualizer": true,
  "scroll_delay_ms": 100
}
```

For a temporary music directory override in Bash or Fish:

```sh
env TMP_MUSIC="$HOME/Music" tmp
```

## Updates and removal

Pull the latest source with `git pull` and run `makepkg -si` (Arch), `make rpm` followed by `sudo dnf reinstall .rpmbuild/RPMS/*/tmp-terminal-music-player-*.rpm` (Fedora), or `make deb` followed by `sudo apt install --reinstall ../tmp-terminal-music-player_*.deb` (Debian).

To remove the package:

- **Arch:** `sudo pacman -R tmp-terminal-music-player-git`
- **Fedora:** `sudo dnf remove tmp-terminal-music-player`
- **Debian:** `sudo apt remove tmp-terminal-music-player`

If you previously installed an older copy to `~/.local/bin/tmp`, it may override `/usr/bin/tmp`. Check with `command -v tmp`.

TMP uses mpv and FFmpeg. The optional visualizer uses Cava and a PulseAudio-compatible monitor. Fedora's `ffmpeg-free` can have fewer codecs than the full FFmpeg build.

[MIT License](LICENSE)
