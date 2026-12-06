<div align="center">

# TMP | Terminal Music Player

<img src="assets/look.gif" alt="TMP" width="800">

</div>

## Install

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

Run `tmp` in Bash or Fish. Artists are grouped alphabetically, and `▶` marks the playing track.

Press **Esc** for the menu → **Settings**. Change color presets or enter any custom `#RRGGBB` accent, toggle artwork, lyrics or visualizer, and adjust scroll speed. Settings are saved in `~/.config/tmp/config.json`. Music continues in the menu.

## Controls

| Key | Action |
| --- | --- |
| `↑` / `↓` | Browse |
| `Enter` | Play |
| `Space` | Pause |
| `←` / `→` | Seek |
| `,` / `.` | Volume |
| `n` / `p` | Next / previous |
| `x` | Shuffle |
| `/` | Search |
| `[` / `]` | Lyrics earlier / later by 0.25s |
| `\` | Reset lyric timing |
| `Esc` | Menu / Settings |
| `q` | Quit |

Timing controls apply to synced lyrics for the current song. Plain lyrics have no timestamps, so their scrolling is approximate.

## Config

`~/.config/tmp/config.json`

```json
{
  "music_directory": "~/Music",
  "show_artwork": true,
  "show_lyrics": true,
  "show_visualizer": true,
  "scroll_delay_ms": 100,
  "color_scheme": 0,
  "custom_accent": "#9fc5d4"
}
```

## Uninstall

- Arch: `sudo pacman -R tmp-terminal-music-player-git`
- Fedora: `sudo dnf remove tmp-terminal-music-player`
- Debian: `sudo apt remove tmp-terminal-music-player`

[MIT License](LICENSE)
