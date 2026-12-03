Name:           wet-wm
Version:        0.1.0
Release:        1%{?dist}
Summary:        A wlroots compositor with optional blur, shadows and animations

License:        MIT
URL:            https://github.com/cippp/wet-wm
Source0:        %{name}-%{version}.tar.gz

BuildRequires:  gcc
BuildRequires:  meson
BuildRequires:  ninja-build
BuildRequires:  pkgconf-pkg-config
BuildRequires:  wlrain-0.21-devel
BuildRequires:  wayland-devel
BuildRequires:  wayland-protocols-devel
BuildRequires:  libxkbcommon-devel
BuildRequires:  pixman-devel
BuildRequires:  fcft-devel
BuildRequires:  libpng-devel
BuildRequires:  libjpeg-turbo-devel
BuildRequires:  dbus-devel

Requires:       wlrain-0.21%{?_isa}

%description
wet-wm is a small Wayland compositor built on the wlrain fork of wlroots:
tiling layouts, a launcher, an infobar and optional blur, box shadows,
rounded corners, title bars and animations. The effects are configuration,
and every one of them is off at 0.

%prep
%autosetup -n %{name}-%{version}

%build
# The tree builds with -Werror in a checkout; RPM's hardening flags add -O2, and
# GCC 16 then warns about a couple of uninitialised paths the compiler cannot
# follow. A distribution build does not get to choose the warning set.
%meson -Dwerror=false
%meson_build

%install
%meson_install

%check
%meson_test

%files
%license LICENSE
%doc README.md
%{_bindir}/wet
%{_datadir}/wayland-sessions/wet.desktop
%{_datadir}/wet/config.example
%{_mandir}/man1/wet.1*
%{_mandir}/man5/wet-config.5*

%changelog
* Tue Dec 01 2026 cippp <cippp@users.noreply.github.com> - 0.1.0-1
- First packaged release: the compositor, its session entry and the example config.
