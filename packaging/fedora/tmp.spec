Name:           tmp-terminal-music-player
Version:        0.1.0
Release:        1%{?dist}
Summary:        Terminal music player
License:        MIT
URL:            https://github.com/home-angexlic/TMP
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  make
BuildRequires:  pkgconf-pkg-config
BuildRequires:  libcurl-devel
BuildRequires:  json-c-devel
BuildRequires:  libpng-devel
BuildRequires:  libjpeg-turbo-devel
BuildRequires:  openssl-devel
Requires:       mpv
Requires:       /usr/bin/ffmpeg
Requires:       /usr/bin/ffprobe
Recommends:     cava
Recommends:     pulseaudio-utils

%description
Terminal music player.

%prep
%autosetup

%build
%make_build

%check
%make_build test

%install
%make_install PREFIX=/usr

%files
%license LICENSE
%{_bindir}/tmp
