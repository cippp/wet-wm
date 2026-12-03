# The two pages, and where their text comes from.
#
# `wet-config(5)` is generated from `config.example` rather than written beside
# it: the example is what a person copies and the page is what describes it, and
# two files saying the same thing is one file that goes stale. The generator is
# `make-config-man.py` (its docstring says what the syntax means), and
# `test/unit/man_test.py` compares the keys the page documents with the keys the
# example names — a key line the generator does not recognise is a key that is
# missing from the page, which is what that test catches.
#
# `wet(1)` is written by hand: it is about the program, not about the keys, and
# there is no file it could come from. `@DATADIR@` is the only thing substituted.

wet_config_5 = custom_target(
	'wet-config.5',
	input: '../config.example',
	output: 'wet-config.5',
	command: [
		python3,
		files('make-config-man.py'),
		'@INPUT@',
		meson.project_version(),
	],
	# A change to the generator is a change to the page: without this the page
	# is only rebuilt when the example moves
	depend_files: files('make-config-man.py'),
	capture: true,
	install: true,
	install_dir: get_option('mandir') / 'man5',
)

wet_1 = configure_file(
	input: 'wet.1',
	output: 'wet.1',
	configuration: {
		'DATADIR': get_option('prefix') / get_option('datadir'),
		'VERSION': meson.project_version(),
	},
)
install_man(wet_1)
