# wet-wm

A tiling Wayland compositor built on [`wlrain`](../wlrain), this repository's
wlroots fork. Blur, shadows, corner radii and animations live in the fork's own
scene graph and renderers, so the build never needs scenefx. The binary is `wet`.

It grew out of **umbrella**, the fixture the scenarios drive; dwl's inline
integration is its reference, not its base. The design — what it inherits, what
it decides, and why the layout is what it is — is in
[`docs/wet-wm.md`](../docs/wet-wm.md), and the effects themselves are described
in [`docs/architecture.md`](../docs/architecture.md).

## Build

`wet` links the fork, not the wlroots your distribution ships. The build looks
for `wlrain-0.21` in pkg-config first; when it is not installed, it builds the
`subprojects/wlrain` symlink to `../../wlrain` as a subproject. That way the
WM always compiles against the sibling checkout that receives the updates,
with no pinned commit to fall behind:

```sh
meson setup build
ninja -C build
```

Without the symlink and without wlrain in pkg-config, `meson setup` stops and
says how to recreate it. To build against a separate wlrain build instead,
point pkg-config at its build directory:

```sh
cd ../wlrain
meson setup build -Dbuildtype=debug -Dexamples=true -Dtests=true
ninja -C build

cd ../wet-wm
PKG_CONFIG_PATH=$PWD/../wlrain/build/meson-uninstalled meson setup build
PKG_CONFIG_PATH=$PWD/../wlrain/build/meson-uninstalled ninja -C build
```

The dependencies are wlroots' own — wayland-server, pixman, libinput,
xkbcommon, wayland-protocols — plus libpng and libjpeg for a wallpaper.
`-Dwallpaper=disabled` builds without them and draws the backdrop from a colour,
a checker or a gradient. `ninja -C build install` is only needed to get `wet`
into `PATH`.

## Starting a session

`wet` with no arguments is a session: the backends `WLR_BACKENDS` names, the
seat's input, and a control channel at `$XDG_RUNTIME_DIR/umbrella-wm.sock`.
`wet -d` adds the debug log, `wet --test` is the headless fixture a scenario
drives, and `wet --dump-config` prints the config that would be read and exits.

**It does not start a D-Bus session bus, and that is on purpose.** A bus belongs
to the session, not to the compositor: one that opens a bus of its own splits a
machine that already has one (a shell started at a graphical login, a
`systemd --user` session) into two halves, and notifications go to the half
nothing is listening on. What a bus is for is everything that is not a Wayland
client of this compositor: `notify-send` and the notification daemon behind it,
portals, and every service started by D-Bus activation.

On that bus the compositor answers as the notification server —
`org.freedesktop.Notifications`, so `notify-send` raises the same plate a `reload`
error does. It is the name and not the bus that is optional: if another daemon
already owns it, that daemon keeps the notifications and `wet` says so once and
stays out, and `-Ddbus=disabled` never looks for libdbus-1 at all. The detail is
in [`docs/wet-wm.md`](../docs/wet-wm.md), "The name on the session bus".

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

They need umbrella's `test-toplevel` client and a renderer — a GPU, or llvmpipe
for `WLR_RENDERER=gles2`. `--suite unit` covers the config parser, the monitor
rules and the background decoders, and needs neither.

## Credits

The compositor, the effects and the scenarios are the work of this project's
author. This README was written by **DeepSeek** (the model behind
[Freebuff](https://freebuff.com)), working with them on the code.
