# Reusable code: no `struct wm`, no include from `src/`.
#
# A library here is "does not depend on the compositor", not "installed" and not
# "optional": it is built into the WM. An option that switches a utility off is a
# promise that nothing in `src/` needs it, and nothing in `src/` can work without
# the rules that decide whether a screen may go dark — so that one has no option.
# The wallpaper decoder is the opposite case, and it is next.

subdir('monitor')

subdir('config')
