# The backdrop: a colour, a checker, a gradient or a picture, and the scene node
# that carries it under everything.
#
# The PNG decoder is the one optional thing in the WM's `lib/`: `-Dwallpaper`
# (the decoded half of the backdrop keeps its old name, so nobody has to relearn
# it) takes libpng out of the build entirely, and `background_image()` then says
# the build cannot read a picture. The colours, the checker and the gradient stay:
# they are what the backdrop has to be for a scenario to measure anything.
lib_background = static_library(
	'background',
	'background.c',
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep, png_dep],
)

background_dep = declare_dependency(
	link_with: lib_background,
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep, png_dep],
)
