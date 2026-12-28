# Example scripts

Small examples of what a script can ask of a running `wet` session, one per
language: POSIX shell, Python and Lua. They are meant to be copied and changed,
not installed by the build. Put one in `$XDG_CONFIG_HOME/wet/scripts/` (or
`~/.config/wet/scripts/`) to call it by a bare name from a rule's `spawn`, or
point a `bind` at its path.

The interfaces they use:

| interface | how |
|---|---|
| `$XDG_RUNTIME_DIR/wet/state` | read it: the current workspace, the outputs and one line per window |
| `$XDG_RUNTIME_DIR/wet/session` | edit one line (`workspace <n>`, `output <name>`, `layout <tile\|float>`) and the compositor applies it when it is written |
| `$XDG_RUNTIME_DIR/wet/rules` | write `rule = ...` lines, merged after the config file's rules for the windows that come next |
| `$XDG_RUNTIME_DIR/wet/settings` | edit the live config, in the config file's own syntax; the watcher reads it back |
| `$UMBRELLA_CONTROL` or `$XDG_RUNTIME_DIR/umbrella-wm.sock` | the control channel: one command per line, replies end in `OK <command>` or `ERR <command>: <message>`; the session must be started with `wet --control` (the `--test` fixture has its own) |
| `wet --ls` | print the state as a tree |

`settings`, `session` and `rules` are applied by the compositor's inotify watch
shortly after the write returns. A script that reads `state` right after an edit
must wait for the line it asked for, as `send-window.py --follow` does; a
`settings` read straight after its own write is the file the script wrote.

The files:

- **`float-later.sh`** — a rule's `spawn` script. It reads the window's `app_id`
  from `state` and adds `rule = <app_id> * float` to the runtime rules file, so
  later windows of the same app float:

  ```sh
  rule = chromium * spawn float-later.sh
  ```

- **`send-window.py`** — moves a window to another workspace by editing the
  `session` file (the compositor applies it when it is written), and with
  `--follow` switches the view through the control channel. Without a client id it moves the focused
  window. It works from a keybinding or as a rule's `spawn` (where the client id
  is appended as the last argument):

  ```sh
  bind super+shift+7 = spawn python3 $HOME/.config/wet/scripts/send-window.py 7 --follow
  rule = firefox "Developer Tools" spawn python3 $HOME/.config/wet/scripts/send-window.py 4
  ```

- **`toggle-blur.lua`** — toggles `blur = 2 4` / `blur = 0 0` in the live
  `settings` file (the compositor applies it when it is written):

  ```sh
  bind super+b = spawn lua $HOME/.config/wet/scripts/toggle-blur.lua
  ```

The details of each file are in the comments at its top.
