# Reusable code: no `struct wm`, no include from `src/`.
#
# A library here is "does not depend on the compositor", not "installed": it is
# built into the WM. Options are for the libraries that have a real dependency to
# leave out — the wallpaper's PNG decoder is the first, and `-Dwallpaper=disabled`
# takes libpng out of the build entirely. The other two have no option on purpose:
# an option is a promise that `src/` works without the thing, and `src/` cannot
# work without the rules of `monitor` or the parse of `config`.

subdir('conf')
subdir('monitor')
subdir('background')
subdir('config')
subdir('icon')
subdir('desktop')
subdir('menu')
subdir('thumbnail')
