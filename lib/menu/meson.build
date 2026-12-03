# The menu's score: two strings and a number. No compositor, no wayland, no
# entries — the list and the plate are the WM's, the order is this.
lib_menu = static_library(
	'menu',
	files('menu.c'),
	include_directories: include_directories('.'),
)

menu_dep = declare_dependency(
	link_with: lib_menu,
	include_directories: include_directories('.'),
)
