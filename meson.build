project(
	'wet-wm',
	'c',
	version: '0.1.0',
	license: 'MIT',
	meson_version: '>=1.3.0',
	default_options: [
		# c23, like wlroots: its logging macros use __VA_OPT__, and with an
		# older standard a wlr_log() call without arguments is a pedantic error
		'c_std=c23',
		'warning_level=3',
		'werror=true',
	],
)

cc = meson.get_compiler('c')
fs = import('fs')

# wlrain comes from pkg-config when it is available (CI and a build against
# the sibling tree's own build directory), or from the subprojects/wlrain
# symlink to ../../wlrain when it is not. Keep the missing case short and
# actionable: a fresh clone without the sibling tree and without wlrain in
# pkg-config is the common first build, and Meson's generic dependency error
# does not say how to fix it.
wlroots_dep = dependency('wlrain-0.21', required: false)
if not wlroots_dep.found()
	wlrain_subproject = meson.current_source_dir() / 'subprojects' / 'wlrain' / 'meson.build'
	if fs.is_file(wlrain_subproject)
		wlroots_dep = dependency('wlrain-0.21', fallback: ['wlrain', 'wlroots'])
	else
		error(
			'wlrain-0.21 was not found in pkg-config and subprojects/wlrain is not linked to the sibling tree.\n' +
			'Run "ln -s ../../wlrain subprojects/wlrain" in the wet-wm checkout, ' +
			'or build wlrain and set PKG_CONFIG_PATH to its build/meson-uninstalled directory.'
		)
	endif
endif
wayland_server_dep = dependency('wayland-server')
# libinput's own device settings (tap-to-click, natural scroll, acceleration)
# are applied through wlr_libinput_get_device_handle() in src/wm.c
libinput_dep = dependency('libinput')
pixman_dep = dependency('pixman-1')
xkbcommon_dep = dependency('xkbcommon')
# Text for the WM's own messages: fcft is the rasterizer a bar in this family of
# compositors uses, and it is the only consumer of a font here. `enabled` is the
# default; `disabled` turns the message into a log line, which is what this WM
# had before it could draw one
text_opt = get_option('text')
if text_opt.disabled()
	# declare_dependency() answers found() with true, so the option is checked
	# again below — a disabled dependency is not in the build at all
	fcft_dep = declare_dependency()
else
	fcft_dep = dependency('fcft', required: text_opt.enabled(),
		not_found_message: 'Required for the WM own messages: install "fcft-devel", or pass "-Dtext=disabled".')
endif
if fcft_dep.found() and not text_opt.disabled()
	add_project_arguments('-DHAVE_FCFT', language: 'c')
endif

# Only for a backdrop from a file. `-Dwallpaper=enabled` (the default) makes the
# decoders required, `disabled` never looks for them (so the dependencies leave
# the build), and `auto` takes the ones that are there — with `disabled`,
# `background_image()` says the build cannot read the picture instead of drawing
# nothing. The option keeps its name: it is about the picture, and nobody has to
# relearn it
wallpaper_opt = get_option('wallpaper')
if wallpaper_opt.disabled()
	png_dep = declare_dependency()
	jpeg_dep = declare_dependency()
else
	png_dep = dependency('libpng', required: wallpaper_opt.enabled(),
		not_found_message: 'Required for a .png backdrop: install "libpng-devel", or pass "-Dwallpaper=disabled".')
	# JPEG is decoded by libjpeg (libjpeg-turbo everywhere), but a build that
	# only has libpng still reads the pictures it was configured with
	jpeg_dep = dependency('libjpeg', required: wallpaper_opt.enabled(),
		not_found_message: 'Required for a .jpg backdrop: install "libjpeg-turbo-devel", or pass "-Dwallpaper=disabled".')
endif

# The compositor's own Tracy zones: the Tracy client is linked into libwlrain,
# so this only asks the compiler for TRACY_ENABLE and takes the Tracy headers
# from the include path that the wlrain pkg-config already exports. Off by
# default; without it the build is unchanged.
if get_option('tracy')
	if not cc.has_header('tracy/TracyC.h', dependencies: wlroots_dep)
		error(
			'-Dtracy=true needs a wlrain build with -Dtracy-profiler=true: ' +
			'configure it, then put its meson-uninstalled on PKG_CONFIG_PATH'
		)
	endif
	add_project_arguments('-DTRACY_ENABLE', language: 'c')
endif

add_project_arguments(
	'-D_POSIX_C_SOURCE=200809L',
	'-DWLR_USE_UNSTABLE',
	'-Wno-unused-parameter',
	language: 'c',
)
# `declare_dependency()` answers found() with true, so the option is checked
# again here: disabled means the decoder is not compiled at all
if png_dep.found() and not wallpaper_opt.disabled()
	add_project_arguments('-DHAVE_LIBPNG', language: 'c')
endif
if jpeg_dep.found() and not wallpaper_opt.disabled()
	add_project_arguments('-DHAVE_LIBJPEG', language: 'c')
endif

# The session bus, for the notifications a bar or a script sends. `enabled` is
# the default and takes libdbus-1 — the protocol library, not a daemon and not
# libsystemd, which a session on another init does not have; `disabled` leaves
# the toast to the channel's `notify` only, which is what this WM had before.
# Optional in the session either way: a bus that is not there is a log line
dbus_opt = get_option('dbus')
if dbus_opt.disabled()
	dbus_dep = declare_dependency()
else
	dbus_dep = dependency('dbus-1', required: dbus_opt.enabled(),
		not_found_message: 'Required for the session bus: install "dbus-devel", or pass "-Ddbus=disabled".')
endif
if dbus_dep.found() and not dbus_opt.disabled()
	add_project_arguments('-DHAVE_DBUS', language: 'c')
endif

# The control channel, shared with umbrella: one library, two compositors. It
# lives in umbrella because that is where it was written and where its own tests
# are; the sources are compiled here directly rather than through a subproject,
# so the two builds cannot drift into two versions of the protocol.
#
# The release tarball carries that tree under vendor/umbrella, because a
# package cannot reach the checkout beside it; `-Dumbrella_dir` is for a
# package that keeps the two somewhere else.
umbrella_opt = get_option('umbrella_dir')
if umbrella_opt != ''
	umbrella_dir = umbrella_opt
elif fs.is_dir(meson.current_source_dir() / 'vendor' / 'umbrella')
	umbrella_dir = 'vendor/umbrella'
else
	umbrella_dir = '../umbrella'
endif
umbrella_path = meson.current_source_dir() / umbrella_dir
# include_directories() wants a path relative to the source directory, and
# umbrella_dir can be an absolute -D value
umbrella_rel = fs.relative_to(umbrella_path, meson.current_source_dir())
control_dir = umbrella_path / 'lib/control'
control_sources = files(
	control_dir / 'control.c',
)

# wlr-layer-shell is not an upstream wayland-protocols protocol: it lives in
# wlroots, and the server header has to be generated because wlroots' own
# `wlr/types/wlr_layer_shell_v1.h` includes it, and the headers of an
# uninstalled wlroots are only reachable through its pkg-config flags, which do
# not name the directory its build puts that header in.
wayland_protos = dependency('wayland-protocols')
wayland_scanner_dep = dependency('wayland-scanner', native: true)
wayland_scanner = find_program(
	wayland_scanner_dep.get_variable('wayland_scanner'),
	native: true,
)
# Where the staging and stable XMLs live: the saver's client headers and the
# layer-shell one above take their protocols from here
wl_protocol_dir = wayland_protos.get_variable('pkgdatadir')
wayland_client_dep = dependency('wayland-client')
layer_shell_xml = files(umbrella_path / 'protocols/wlr-layer-shell-unstable-v1.xml')
layer_shell_server_header = custom_target(
	'wlr-layer-shell-server-header',
	input: layer_shell_xml,
	output: 'wlr-layer-shell-unstable-v1-protocol.h',
	command: [wayland_scanner, 'server-header', '@INPUT@', '@OUTPUT@'],
)

# One file per thing the compositor does, and one header for what they share:
# the WM, a client's life, popups, layer surfaces, outputs, the effects, the
# card, the animation, the control channel's commands, the config file, the two
# runtime files (state and settings), that state read back as a tree (--ls), the
# protocols it answers by itself (src/protocols/), and main.
sources = files(
	'src/main.c',
	'src/wm.c',
	'src/layout/layout.c',
	'src/layout/tile.c',
	'src/layout/monocle.c',
	'src/layout/grid.c',
	'src/layout/deck.c',
	'src/client.c',
	'src/popup.c',
	'src/layer.c',
	'src/output.c',
	'src/shoot.c',
	'src/card.c',
	'src/effects.c',
	'src/animation.c',
	'src/weld.c',
	'src/control.c',
	'src/config.c',
	'src/runtime.c',
	'src/ls.c',
	'src/notify.c',
	'src/titlebar.c',
	'src/bar.c',
	'src/infobar.c',
	'src/calendar.c',
	'src/history.c',
	'src/menu.c',
	'src/welcome.c',
	'src/idle.c',
	'src/lock.c',
	'src/modules.c',
	'src/text.c',
	'src/picture.c',
	'src/notify_dbus.c',
	'src/sound.c',
	'src/protocols/clipboard.c',
	'src/protocols/activation.c',
	'src/protocols/cursor_shape.c',
	'src/protocols/toplevel_icon.c',
	'src/protocols/text_input.c',
	'src/protocols/foreign_toplevel.c',
	'src/protocols/capture.c',
	'src/output_management.c',
	'src/protocols/system_bell.c',
)

python3 = find_program('python3')

# The pages, one of them generated from the example that a person copies
subdir('man')

subdir('lib')
# The lock screen this project draws itself, as a client of this compositor
subdir('saver')

wet_exe = executable(
	'wet',
	sources,
	layer_shell_server_header,
	control_sources,
	include_directories: include_directories('src', 'lib', 'lib/monitor',
		'lib/config', 'lib/background', 'lib/icon', 'lib/menu', 'lib/desktop',
		'lib/thumbnail', umbrella_rel / 'lib/control'),
	link_with: [lib_monitor, lib_config, lib_desktop, lib_menu],
	dependencies: [wlroots_dep, wayland_server_dep, libinput_dep, pixman_dep,
		xkbcommon_dep, background_dep, icon_dep, fcft_dep, dbus_dep,
		thumbnail_dep],
	install: true,
)

install_data('config.example',
	install_dir: get_option('datadir') / 'wet')
install_data('data/wet.desktop',
	install_dir: get_option('datadir') / 'wayland-sessions')

# The unit tests: no output, no client, no renderer — a compositor build without
# `-Dtest_client` still runs these, which is the point of the split
monitor_unit = executable(
	'monitor_unit',
	'test/unit/monitor_test.c',
	include_directories: include_directories('lib/monitor'),
	link_with: lib_monitor,
)
test('monitor_unit', monitor_unit, suite: 'unit')

desktop_unit = executable(
	'desktop_unit',
	'test/unit/desktop_test.c',
	include_directories: include_directories('lib/desktop'),
	link_with: lib_desktop,
)
test('desktop_unit', desktop_unit, suite: 'unit')

config_unit = executable(
	'config_unit',
	'test/unit/config_test.c',
	include_directories: include_directories('lib/monitor', 'lib/config',
		'lib/background'),
	link_with: [lib_monitor, lib_config, lib_desktop],
	dependencies: [wlroots_dep, xkbcommon_dep],
)
test('config_unit', config_unit, suite: 'unit')

# The decoder, from bytes: no file, no output, no renderer. With
# `-Dwallpaper=disabled` the same test runs and asserts the other half — that the
# build says it cannot read a picture instead of drawing nothing.
background_unit = executable(
	'background_unit',
	'test/unit/background_test.c',
	dependencies: [background_dep, png_dep, jpeg_dep],
)
test('background_unit', background_unit, suite: 'unit')

# The theme and the rasterizer, from a theme written into a temporary data
# directory: no file installed, no output, no renderer. With `-Dsvg=false` the
# same test runs and asserts the other half — the build says it cannot read an
# SVG — which is why the picture it writes is an SVG
icon_unit = executable(
	'icon_unit',
	'test/unit/icon_test.c',
	c_args: icon_args,
	dependencies: [icon_dep],
)
test('icon_unit', icon_unit, suite: 'unit')

# The menu's order, from two strings: no entries, no output, no renderer. The
# plate that draws the list is the WM's business; the order it draws in is here
menu_unit = executable(
	'menu_unit',
	'test/unit/menu_test.c',
	dependencies: [menu_dep],
)
test('menu_unit', menu_unit, suite: 'unit')

# The man page is generated from the example, so what is checked is the
# generator: every key the example names has a line of its own on the page, and
# the page invents none. No output, no client, no renderer
man_unit = files('test/unit/man_test.py')
test(
	'man_unit',
	python3,
	args: [man_unit, files('config.example'), wet_config_5],
	suite: 'unit',
)

# The scenarios that need this compositor and not the fixture: the fixture has no
# config file, so none of these can run there. The test client is umbrella's,
# taken as a path at configure time
# (`-Dtest_client=.../umbrella/build/test-toplevel`) rather than built twice.
fs = import('fs')
test_client = get_option('test_client')
if test_client != ''
	# A relative path is used exactly as given, and a scenario runs from the build
	# directory: `-Dtest_client=../umbrella/build/test-toplevel` reads right from
	# the source directory and points at nothing when a test starts, which is 41
	# failing scenarios that all say the client is missing
	if not fs.is_absolute(test_client)
		warning('test_client: pass an absolute path — ' + test_client +
			' is relative to the build directory when a scenario runs')
	endif
	foreach scenario : ['config', 'config_spawn', 'config_effects', 'nested',
		'config_autostart', 'config_wallpaper', 'startup_command',
		'config_duplicate_bind', 'tiled_state', 'protocols', 'urgent_switch',
		'workspace_swap', 'dialog', 'toplevel_list',
		'fullscreen', 'maximize', 'gaps', 'snap', 'snap_window', 'tile_smaller',
		'tile_even', 'damage',
		'modifiers', 'master',
		'workspace_layout', 'workspace_settings', 'workspaces_count', 'layouts',
		'focus_walk',
		'effects_release', 'layer_corners', 'border_gradient',
		'smart_border', 'squircle', 'close_animation', 'zoom_animation', 'slide', 'state_slide', 'frame_follow',
		'animation_choice', 'startup_inhibit', 'focus_fade', 'focus_sweep', 'vignette', 'warp',
		'warp_rotated', 'warp_resize', 'warp_smoothing', 'tile_spring',
		'vignette_pointer',
		'filter_unfocused',
		'workspace_slide',
		'workspace_fade',
		'slide_width',
		'config_example',
		'multi_output', 'monitor_off', 'monitor_follow', 'rules', 'corner_radius_rotated', 'layer_shell_blur', 'vk_blur_no_blend',
		'wallpaper_cache', 'blur_resample', 'blur_corner', 'blur_round_tile', 'blur_style', 'blur_kind', 'drag_fade',
		'drag_opaque', 'protocol_blur',
		'buttons_arc',
		'background_gradient', 'background_fit', 'config_dump',
		'runtime_files', 'ls', 'settings_watch', 'session_watch', 'watch_fast',
		'write_race', 'spawn_rule',
		'settings_effective', 'control_help',
		'state_format', 'runtime_owner',
		'border_unfocused',
		'frame_geometry', 'shoot', 'peek', 'background_effect_partial', 'monitor_mode', 'popup_unconstrain', 'popup_submenu',
		'layer_input', 'popup_panel', 'popup_corner', 'text_input_focus',
		'idle_actions',
		'layer_notification', 'notify_dbus', 'notify_history',
		'maximize_early', 'maximize_late', 'maximize_float', 'maximize_then_tile',
		'commit_restart', 'revive_dark', 'revive_grace',
		'float_ontop',
		'default_binds', 'shadow_options', 'glow', 'send_follow', 'send_tile', 'new_window',
		'float_close', 'cursor_surface', 'state_maximize',
		'input', 'monitor_description', 'monitor_position', 'placement',
		'titlebar', 'titlebar_sweep', 'csd_frame', 'bar', 'infobar',
		'infobar_space',
		'minimize', 'minimize_workspace', 'minimize_animation', 'sticky', 'weld', 'idle',
		'arrange_reply',
		'presentation',
		'bar_glow',
		'bar_off_output', 'bars_output_destroy',
		'opacity', 'theater', 'menu', 'menu_output', 'menu_slide',
		'menu_subtext', 'menu_blur', 'control_fuzz', 'welcome',
		'fullscreen_chrome', 'workspace_return',
		'float_box', 'float_mix', 'tile_from_float', 'grid', 'deck', 'subsurface_radius', 'drag_tiling', 'drag_bar', 'drag_split', 'drag_reorder', 'drag_snap_output', 'pointer_screen',
		'sloppy_focus']
		test(
			scenario,
			python3,
			args: [
				files('test' / (scenario + '.py')),
				wet_exe.full_path(),
				test_client,
			],
			suite: 'gpu',
			timeout: 120,
		)
	endforeach

	# The session lock needs a second client: a locker is not a window, so it is not
	# a mode of the one above — this one takes the lock and paints its surface
	test_lock = get_option('test_lock')
	if test_lock != ''
		if not fs.is_absolute(test_lock)
			warning('test_lock: pass an absolute path — ' + test_lock +
				' is relative to the build directory when a scenario runs')
		endif
		test(
			'session_lock',
			python3,
			args: [
				files('test/session_lock.py'),
				wet_exe.full_path(),
				test_client,
				test_lock,
			],
			suite: 'gpu',
			timeout: 120,
		)
	endif

	# The lock screen this project draws itself. It is built here, not by
	# umbrella, so its path is the build's own — and it is a scenario of its own
	# because the picture is what it is about: the veil, the rain, the blur
	test(
		'saver',
		python3,
		args: [
			files('test/saver.py'),
			wet_exe.full_path(),
			test_client,
			saver_exe.full_path(),
		],
		suite: 'gpu',
		timeout: 120,
	)

	# The toast: the one thing here that draws text, so it is registered only when
	# the build has a font (fcft found, and the option not turned off). Without
	# one the message is a log line and this scenario has nothing to look at
	if fcft_dep.found() and not text_opt.disabled()
		test(
			'notify',
			python3,
			args: [
				files('test/notify.py'),
				wet_exe.full_path(),
			],
			suite: 'gpu',
			timeout: 120,
		)
		# The OSD: a value plate of the WM's own, no history and its own clock
		test(
			'osd',
			python3,
			args: [
				files('test/osd.py'),
				wet_exe.full_path(),
			],
			suite: 'gpu',
			timeout: 120,
		)
		# The OSD over a blurred backdrop, and its icon (test/osd_blur.py)
		test(
			'osd_blur',
			python3,
			args: [
				files('test/osd_blur.py'),
				wet_exe.full_path(),
			],
			suite: 'gpu',
			timeout: 120,
		)
		# The font, which is the one setting whose value is prose: a pattern
		# with a space in it, which no other key here takes
		test(
			'notify_font',
			python3,
			args: [
				files('test/notify_font.py'),
				wet_exe.full_path(),
			],
			suite: 'gpu',
			timeout: 120,
		)
		# The card a notification with a body is: bold title, body rows, big
		# avatar (test/notify_card.py)
		test(
			'notify_card',
			python3,
			args: [
				files('test/notify_card.py'),
				wet_exe.full_path(),
			],
			suite: 'gpu',
			timeout: 120,
		)
		# A config error is not a toast: it stays until clicked and it is on
		# every output (test/config_error.py)
		test(
			'config_error',
			python3,
			args: [
				files('test/config_error.py'),
				wet_exe.full_path(),
			],
			suite: 'gpu',
			timeout: 120,
		)
	endif

	# XWayland: the one scenario whose client is outside the tree, an X11 program.
	# It needs the Xwayland binary, a client (xterm) and x11-utils, which reads the
	# geometry and the active window back from the X server; a machine without
	# them does not register the test instead of failing it
	xterm_program = find_program('xterm', required: false)
	xwayland_program = find_program('Xwayland', required: false)
	xwininfo_program = find_program('xwininfo', required: false)
	xprop_program = find_program('xprop', required: false)
	# An X11 window on a slide: its one surface has no clip tree, so the test
	# reads the animated box's far corner while the spring runs
	if xterm_program.found() and xwayland_program.found()
		test(
			'x11_slide',
			python3,
			args: [
				files('test/x11_slide.py'),
				wet_exe.full_path(),
			],
			suite: 'gpu',
			timeout: 120,
		)
	endif
	if xterm_program.found() and xwayland_program.found() \
			and xwininfo_program.found() and xprop_program.found()
		test(
			'xwayland',
			python3,
			args: [
				files('test/xwayland.py'),
				wet_exe.full_path(),
				test_client,
			],
			suite: 'gpu',
			timeout: 120,
		)
		# An X11 menu, which is drawn and has to be clickable: the menu is the
		# program's own, opened at the X level with xdotool, and what the test
		# asks the compositor is where the pointer landed
		xdotool_program = find_program('xdotool', required: false)
		if xdotool_program.found()
			test(
				'xwayland_menu',
				python3,
				args: [
					files('test/xwayland_menu.py'),
					wet_exe.full_path(),
					test_client,
				],
				suite: 'gpu',
				timeout: 120,
			)
		endif
		# The clipboard across the two shells: an X11 client on one side, the
		# wl-clipboard programs on the other. Both sides are outside the tree, so
		# the test is only registered when all of them are here
		wl_copy_program = find_program('wl-copy', required: false)
		wl_paste_program = find_program('wl-paste', required: false)
		xclip_program = find_program('xclip', required: false)
		if wl_copy_program.found() and wl_paste_program.found() \
				and xclip_program.found()
			test(
				'xwayland_clipboard',
				python3,
				args: [
					files('test/xwayland_clipboard.py'),
					wet_exe.full_path(),
					test_client,
				],
				suite: 'gpu',
				timeout: 120,
			)
		endif
	endif

	# The clipboard's client is wl-clipboard: it is the one program here that
	# speaks wl_data_control and wp_primary_selection, and without it the
	# scenario has nothing to copy with — a build that has no wl-clipboard skips
	# the scenario instead of failing
	wl_copy = find_program('wl-copy', required: false)
	wl_paste = find_program('wl-paste', required: false)
	if wl_copy.found() and wl_paste.found()
		test(
			'clipboard',
			python3,
			args: [
				files('test/clipboard.py'),
				wet_exe.full_path(),
				wl_copy,
				wl_paste,
			],
			suite: 'gpu',
			timeout: 120,
		)
		# The other half: the same seat, reached by a client's own copy with a
		# serial from the keyboard, which is the path a terminal takes
		test(
			'clipboard_key',
			python3,
			args: [
				files('test/clipboard_key.py'),
				wet_exe.full_path(),
				test_client,
				wl_paste,
			],
			suite: 'gpu',
			timeout: 120,
		)
	endif

	# grim is the screenshot client, and the only one here that speaks
	# wlr-screencopy: a build without it skips this test instead of failing
	grim = find_program('grim', required: false)
	if grim.found()
		test(
			'screencopy',
			python3,
			args: [
				files('test/screencopy.py'),
				wet_exe.full_path(),
				test_client,
				grim,
			],
			suite: 'gpu',
			timeout: 120,
		)
		# The same client, asking for a window instead of an output:
		# ext-image-copy-capture, which is the only protocol that can name one
		test(
			'capture_protocol',
			python3,
			args: [
				files('test/capture_protocol.py'),
				wet_exe.full_path(),
				test_client,
				grim,
			],
			suite: 'gpu',
			timeout: 120,
		)
	endif

	# wlr-randr is the client of wlr-output-management: a build without it skips
	# the scenario instead of failing
	wlr_randr = find_program('wlr-randr', required: false)
	if wlr_randr.found()
		test(
			'output_management',
			python3,
			args: [
				files('test/output_management.py'),
				wet_exe.full_path(),
				wlr_randr,
			],
			suite: 'gpu',
			timeout: 120,
		)
	endif

	# foot is the client the tiled state was found on, and the one that fills a
	# tile only when it is told: a build without it skips the capture instead of
	# failing
	foot = find_program('foot', required: false)
	if foot.found()
		test(
			'foot_tiled',
			python3,
			args: [
				files('test/foot_tiled.py'),
				wet_exe.full_path(),
				foot,
			],
			suite: 'gpu',
			timeout: 120,
		)
	endif

	# A browser is the client this was measured with: it sends no notification to
	# a server that cannot take an action, whatever the message says. The test
	# Firefox is in `tools/` and is not something a machine has to have, so the
	# scenario is registered only where that binary is. It is in a suite of its
	# own, `browser`, because it starts a browser: the everyday run is
	# `meson test --no-suite browser`, and the browser run is
	# `meson test --suite browser` — anything that needs Firefox goes there
	firefox = fs.exists('../tools/firefox-nightly/firefox')
	if firefox
		test(
			'notify_firefox',
			python3,
			args: [
				files('test/notify_firefox.py'),
				wet_exe.full_path(),
				meson.current_source_dir() + '/../tools/firefox-nightly/firefox',
			],
			suite: 'browser',
			timeout: 240,
		)
	endif
endif
