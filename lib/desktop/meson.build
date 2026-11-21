# The desktop entry: `firefox` to a `.desktop` file, and its `Exec` to a command
# line. No compositor and no wayland — a launcher's list is the files the desktop
# already installs, and reading them is arithmetic on paths and lines.
lib_desktop = static_library(
	'desktop',
	files('desktop.c'),
	include_directories: include_directories('.'),
)

desktop_dep = declare_dependency(
	link_with: lib_desktop,
	include_directories: include_directories('.'),
)
