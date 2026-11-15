# The backdrop: a scene buffer per output, filled from main memory, from a colour,
# a checker or (with the decoder) a PNG.
#
# The decoder is the one optional thing in the WM's `lib/`: `-Dwallpaper=disabled`
# builds this without libpng at all, so the dependency leaves the build and
# `wallpaper_path` says the build cannot read a picture — which is a gate on a real
# dependency, not on a rule the compositor needs. A colour and a checker are still
# there, because they are what the backdrop has to be for a scenario to measure
# anything.
lib_wallpaper = static_library(
	'wallpaper',
	'wallpaper.c',
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep, png_dep],
)

wallpaper_dep = declare_dependency(
	link_with: lib_wallpaper,
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep, png_dep],
)
