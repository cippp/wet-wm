# The icon: a name and a theme to pixels. No `struct wm`, no scene node — the
# caller draws it.
#
# Two decoders, both optional for a real reason: libpng is the one the backdrop
# already needs, and it stays out when `-Dwallpaper=disabled` says so; nanosvg is
# vendored, so `-Dsvg=disabled` is the only way to drop it, and then a theme that
# only installs an SVG is refused with a message instead of a blank square.
#
# `nanosvg/` is third-party code: it is built in its own target with `-w`. Fixing
# its warnings would mean editing a vendored file, which is how a dependency stops
# being the version it says it is; a patch queue for two headers is worse than the
# warnings.

# nanosvg does its arithmetic in `floorf` and friends, and a static library does
# not carry them: libm is the one thing the vendored code asks for
m_dep = cc.find_library('m', required: false)

svg_opt = get_option('svg')
svg_sources = []
icon_args = []
if svg_opt
	svg_sources = files('nanosvg/nanosvg.c')
	icon_args += '-DHAVE_NANOSVG'
endif

lib_icon = static_library(
	'icon',
	files('icon.c'),
	include_directories: include_directories('.'),
	dependencies: [png_dep, m_dep],
	c_args: icon_args,
)

icon_link = [lib_icon]
if svg_opt
	icon_link += static_library(
		'icon-vendor',
		svg_sources,
		include_directories: include_directories('nanosvg'),
		c_args: ['-w'],
		dependencies: [m_dep],
	)
endif

icon_dep = declare_dependency(
	link_with: icon_link,
	include_directories: include_directories('.'),
	dependencies: [png_dep, m_dep],
)
