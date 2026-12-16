# A scene node rendered at a scale, for the compositor's own consumers: no
# `struct wm`, no protocol. Wlroots is needed because the render is a scene
# output, the same one a capture source uses.
lib_thumbnail = static_library(
	'thumbnail',
	files('thumbnail.c'),
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep],
)

thumbnail_dep = declare_dependency(
	link_with: lib_thumbnail,
	include_directories: include_directories('.'),
	dependencies: [wlroots_dep],
)
