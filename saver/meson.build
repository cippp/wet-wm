# The lock screen this project draws itself: a client, and not a compositor
# feature. It speaks the two staging protocols a lock and a blur need, and only
# the client side of them — the compositor's halves are wlroots'.
session_lock_xml = wl_protocol_dir / 'staging/ext-session-lock/ext-session-lock-v1.xml'
session_lock_client_header = custom_target(
	'ext-session-lock-client-header',
	input: session_lock_xml,
	output: 'ext-session-lock-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
session_lock_private_code = custom_target(
	'ext-session-lock-private-code',
	input: session_lock_xml,
	output: 'ext-session-lock-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

bg_effect_xml = wl_protocol_dir / 'staging/ext-background-effect/ext-background-effect-v1.xml'
bg_effect_client_header = custom_target(
	'ext-background-effect-client-header',
	input: bg_effect_xml,
	output: 'ext-background-effect-v1-client-protocol.h',
	command: [wayland_scanner, 'client-header', '@INPUT@', '@OUTPUT@'],
)
bg_effect_private_code = custom_target(
	'ext-background-effect-private-code',
	input: bg_effect_xml,
	output: 'ext-background-effect-v1-protocol.c',
	command: [wayland_scanner, 'private-code', '@INPUT@', '@OUTPUT@'],
)

saver_exe = executable(
	'wet-saver',
	[
		'saver.c',
		session_lock_client_header,
		session_lock_private_code,
		bg_effect_client_header,
		bg_effect_private_code,
	],
	dependencies: [wayland_client_dep],
)
