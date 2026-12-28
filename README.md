# wet-wm

A tiling Wayland compositor built on [`wlrain`](https://github.com/cippp/wlrain),
the wlroots fork with effects in its own scene graph and renderers. Blur,
shadows, corner radii and animations never need scenefx. The binary is `wet`.

It grew out of **umbrella**, the test compositor the scenarios drive;
[dwl-wlrain](https://github.com/cippp/dwl-wlrain) is its reference integration,
not its base.

## Build

`wet` links the fork `wlrain-0.21`, not the wlroots your distribution ships,
and it compiles the control channel and the layer-shell XML from `umbrella`.
Put the three repositories side by side:

```sh
git clone https://github.com/cippp/wlrain
git clone https://github.com/cippp/umbrella
git clone https://github.com/cippp/wet-wm
cd wet-wm
meson setup build
ninja -C build
```

`meson setup` looks for `wlrain-0.21` in pkg-config first, then in
`subprojects/wlrain` (a symlink to `../../wlrain`, which resolves in the layout
above). For the control channel it uses `vendor/umbrella` if present, then
`../umbrella`; `-Dumbrella_dir=/path/to/umbrella` names it directly. If wlrain
is installed (`sudo ninja -C ../wlrain/build install`), only umbrella still has
to be reachable. Without either wlrain source, `meson setup` stops and says how
to point it at the tree or its uninstalled pkg-config files.

```sh
cd ../wlrain
meson setup build -Dbuildtype=debug -Dexamples=true -Dtests=true
ninja -C build

cd ../wet-wm
PKG_CONFIG_PATH=$PWD/../wlrain/build/meson-uninstalled meson setup build
PKG_CONFIG_PATH=$PWD/../wlrain/build/meson-uninstalled ninja -C build
```

Dependencies: wlroots' own (wayland-server, pixman, libinput, xkbcommon,
wayland-protocols), plus optional pieces chosen per build: fcft for text (`-Dtext=disabled`),
libpng and libjpeg for a wallpaper (`-Dwallpaper=disabled` draws a colour,
checker or gradient), libdbus-1 for notifications (`-Ddbus=disabled`), and
nanosvg for SVG icons (`-Dsvg=false`). `ninja -C build install` puts `wet` in
`PATH`.

## Starting a session

`wet` with no arguments is a session: the backends `WLR_BACKENDS` names and the
seat's input. It has no control channel. `wet --control` adds one, at
`$XDG_RUNTIME_DIR/umbrella-wm.sock` (or `$UMBRELLA_CONTROL`); that is what the
example scripts talk to, so start the session with `--control` when a script
needs it. `wet -d` adds the debug log, `wet --test` is the headless
fixture a scenario drives (with its own channel), and `wet --dump-config` prints
the config that would be read and exits.

**It does not start a D-Bus session bus, and that is on purpose.** A bus belongs
to the session, not to the compositor: one that opens a bus of its own splits a
machine that already has one (a shell started at a graphical login, a
`systemd --user` session) into two halves, and notifications go to the half
nothing is listening on. What a bus is for is everything that is not a Wayland
client of this compositor: `notify-send` and the notification daemon behind it,
portals, and every service started by D-Bus activation.

On that bus the compositor answers as the notification server —
`org.freedesktop.Notifications`, so `notify-send` raises the same plate a
`reload` error does. It is the name and not the bus that is optional: if another
daemon already owns it, that daemon keeps the notifications and `wet` says so
once and stays out, and `-Ddbus=disabled` never looks for libdbus-1 at all.

So start the session with a bus, unless the shell you start `wet` from already
has one. The launcher:

```sh
#!/bin/sh
# wet-wm session launcher.
#
# The bus lives as long as the session and dies with it; a session that already
# has one is left alone, so nothing is split in two.
if [ -z "$DBUS_SESSION_BUS_ADDRESS" ]; then
	exec dbus-run-session -- wet "$@"
fi
exec wet "$@"
```

Keep it as `wet-session` next to `wet` (`install -Dm755 wet-session
~/.local/bin/wet-session`) and start it from a TTY, for instance `exec
wet-session` at the end of `~/.zprofile`. If you would rather not keep a file
for it, the one-line version does the same job:

```sh
exec dbus-run-session -- wet
```

On a systemd machine the user bus is usually already there as
`$XDG_RUNTIME_DIR/bus`, and exporting
`DBUS_SESSION_BUS_ADDRESS=unix:path=$XDG_RUNTIME_DIR/bus` is enough — no second
daemon.

Without a bus the failure is quiet, and it is worth knowing what it looks like:
`notify-send` in a `spawn` binding writes its error to the compositor's stderr
(the TTY, where nobody is looking) and the rest of the command still runs, so
the volume changes and the notification never appears; portals and
D-Bus-activated clients start without `WAYLAND_DISPLAY` and cannot connect.
`wet` exports `WAYLAND_DISPLAY` to the children it starts (`exec =` lines and
`spawn` bindings), so those are fine.

## Configuration

One plain-text file, read at startup and again on `reload`:

- `~/.config/wet/config`, or `$WET_CONFIG` when it is set.
- `$XDG_RUNTIME_DIR/wet/settings` is the **live** one: the config in effect, in
  the same syntax, written by the compositor and read back a second after you
  save it. Edit that file to watch blur, gaps or a binding change while the
  session runs — no `reload`, no restart. Saving `~/.config/wet/config` changes
  nothing until a `reload`; that is the file the session starts from.
- `config.example` is the whole vocabulary, commented; a scenario
  (`test/config_example.py`) keeps it honest, so every key in it is a key the
  parser takes.
- `wet --dump-config` prints that config in the file's own syntax, with the
  source path and a line number for each entry — the first thing to reach for
  when a binding does not do what you think.

A small one:

```sh
mod = super
bind super+return = spawn foot
bind XF86AudioRaiseVolume = spawn $HOME/.config/wet/vol up
exec = waybar
```

`spawn` goes through `/bin/sh -c`, so `~`, `$HOME` and pipes work, and `exec =`
programs start once, when the compositor's socket exists.

## Wallpapers

`wallpapers/` holds a set of rain, umbrella and wet-glass backdrops for the
project. Point `background` at one of them to use it; the list is in
[`wallpapers/README.md`](wallpapers/README.md).

## Scripts

`scripts/` has small examples of the runtime interfaces, one each in POSIX
shell, Python and Lua: `float-later.sh` is a rule's `spawn` script that reads
`state` and writes a runtime rule, `send-window.py` edits `session` and uses the
control channel, and `toggle-blur.lua` edits the live `settings`. See
[`scripts/README.md`](scripts/README.md) for the interfaces and the config lines.
The control channel needs `wet --control` (or `--test` for the fixture); the
runtime files apply through the inotify watch, with the one-second timer as
fallback, without it.

## Effects

All of them are off at `0`, and with all of them off the render path takes no
extra pass:

```sh
blur = 2 4        # passes, radius
shadow = 12
radius = 6
animations = 200  # milliseconds
```

## Tests

```sh
PKG_CONFIG_PATH=$PWD/../wlrain/build/meson-uninstalled \
	meson setup build -Dtest_client=$PWD/../umbrella/build/test-toplevel
meson test -C build --suite unit
meson test -C build --suite gpu
```

The scenarios live in `test/` and drive the compositor over its control
channel; each one runs alone as well:

```sh
python3 -u test/config.py build/wet $PWD/../umbrella/build/test-toplevel
```

They import the harness from `../umbrella/test` and need umbrella's
`test-toplevel` client and a renderer — a GPU, or llvmpipe for
`WLR_RENDERER=gles2`. `--suite unit` covers the config parser, the monitor
rules and the background decoders, and needs neither.

## Vibe coding

This is a **vibe coding** project: most of the code and documentation were
written with [DeepSeek](https://www.deepseek.com) in
[Freebuff](https://freebuff.com), after many discussions with
[Lumo](https://lumo.proton.me), and with ideas from
[scenefx](https://github.com/wlrfx/scenefx). The human maintainer set the
direction and tested the result; correctness rests on the test suites, pixel
checks and benchmarks, not on the authorship.
