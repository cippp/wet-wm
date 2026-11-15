# The backdrop: a colour, a checker, a gradient or a picture, and the scene node
# that carries it under everything.
#
# The picture decoders are the optional things in the WM's `lib/`: `-Dwallpaper`
# (the decoded half of the backdrop keeps its old name, so nobody has to relearn
# it) takes libpng and libjpeg out of the build entirely, and
# `background_image()` then says the build cannot read a picture. Either decoder
# can be missing on its own, and then only that format is refused. The colours,
# the checker and the gradient stay: they are what the backdrop has to be for a
# scenario to measure anything.
lib_background = static_library(
	'background',
	'background.c',
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep, png_dep, jpeg_dep],
)

background_dep = declare_dependency(
	link_with: lib_background,
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep, png_dep, jpeg_dep],
)
