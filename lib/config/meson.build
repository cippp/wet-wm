# The config file, parsed: text in, `struct config` out. It names wlroots types
# (a binding's modifiers, the corner radii) and xkbcommon's keysyms, because that
# is the vocabulary of the file, and nothing of the compositor — which is why its
# test runs without one.
lib_config = static_library(
	'config',
	'config.c',
	include_directories: include_directories('.', '../conf', '../monitor',
		'../background'),
	dependencies: [wlroots_dep, xkbcommon_dep],
	link_with: [lib_conf, lib_monitor],
)
