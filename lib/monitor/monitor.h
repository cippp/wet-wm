/*
 * The screens that are switched off: the names, and what to do about them.
 *
 * This is the half of `monitor <name> off` that is a decision, not a commit:
 * whether a screen may go dark at all (the last one may not — a session with no
 * screen is a session with no windows), whether one has to come back (nothing is
 * drawing and a panel was switched off), and what mode to ask for when a screen
 * is enabled (a panel that came back on a cable has no mode, and wlroots refuses
 * to enable one).
 *
 * It is here, and not in `output.c`, because none of it needs a compositor: the
 * rules are functions of counts and names, and the scene, the output layout and
 * the DPMS commit that carry them out stay in the WM. That is the split `lib/`
 * means — a decision with a unit test, and the side effects next to the state
 * they change — not "a library someone else links".
 */

#ifndef WET_MONITOR_H
#define WET_MONITOR_H

#include <stdbool.h>
#include <stddef.h>

/* How many screens may be switched off by name — the config's `monitor` lines
 * and the channel's commands together — and how long a name may be */
#define MONITOR_NAMES_MAX 8
#define MONITOR_NAME_MAX 64

struct monitor_names {
	char names[MONITOR_NAMES_MAX][MONITOR_NAME_MAX];
	int count;
};

/* Is this screen in the set? */
bool monitor_names_has(const struct monitor_names *set, const char *name);

/* Records (`off`) or forgets a name. False when the set is full and the name is
 * new, or when the name does not fit; a request the set already reflects is
 * true, because the caller asked for a state and the state is that one. The
 * order is not a promise: removing a name takes the last one into its place. */
bool monitor_names_set(struct monitor_names *set, const char *name, bool off);

/* May a screen be switched off while `active` screens are drawing? The last one
 * may not: the person who asked would be left with a compositor that cannot
 * show anything, and no key that brings it back. */
bool monitor_off_refused(int active);

/* Does a screen that was switched off have to come back? Nothing is drawing and
 * at least one screen was switched off by name: the name stays in the set (the
 * config still says what it says), so the panel goes dark again as soon as
 * another screen is there. */
bool monitor_should_revive(int active, bool has_off);

enum monitor_mode {
	/* The screen has a mode and a refresh rate: commit it enabled, nothing
	 * else. A panel coming back from `monitor off` is this case — it keeps its
	 * mode through the DPMS commit. */
	MONITOR_MODE_KEEP,
	/* No mode at all: a screen that came back on a cable. The preferred mode is
	 * the answer dwl gives a monitor nobody configured. */
	MONITOR_MODE_PREFERRED,
	/* A mode with no refresh rate is a mode a client cannot turn into a frame
	 * interval: GTK4 divides a second by the rate in mHz and dies on the zero.
	 * 60 Hz is wlroots' own fallback. */
	MONITOR_MODE_CUSTOM,
};

/* What to ask for when enabling a screen, from what wlroots reports for it. */
enum monitor_mode monitor_mode_for(bool has_mode, int width, int height,
		int refresh);

/* A `monitor` line that says what a screen is enabled with: the mode, and
 * optionally the scale, the transform and the place. A name with no line at all
 * is the wlroots answer (preferred), which is what `monitor_mode_for()` gives.
 *
 * It is a rule and not a state, for the same reason the off set is: it is what
 * the file says, it is matched by name when the screen is enabled, and it does
 * not change because somebody set a mode with `wlr-randr` — the next `reload` or
 * the next replug puts the file's answer back. */
struct monitor_rule {
	char name[MONITOR_NAME_MAX];
	// The line named the screen by what it says about itself — `monitor =
	// "U2720Q"` — and not by its connector. The name is then a piece of the
	// description, matched without case; a connector's number is the cable's
	// (a dock, a rotated cable, another enumeration), the model is the screen's.
	bool by_description;
	// The mode: a size, and a refresh rate in mHz. A zero refresh rate means
	// "the one the screen already has for that size", which is what a panel
	// knows and a config line does not
	int width, height, refresh;
	// 0 means "as it is", -1 too: a line may name only a mode
	double scale;
	int transform;
	// The place the line gives the screen in the layout — `pos <x>,<y>`. Unset
	// is the order's place, which is what a screen nobody placed has; a place is
	// not part of the "whole answer" the mode and the scale are, because a
	// screen's slot in the layout is not a property of the panel
	bool placed;
	int x, y;
};

#define MONITOR_RULES_MAX MONITOR_NAMES_MAX

struct monitor_rules {
	struct monitor_rule list[MONITOR_RULES_MAX];
	int count;
};

/* Records a rule, replacing the one for that name. False when the set is full
 * and the name is new, or when the name or the numbers do not fit; a rule the set
 * already has is replaced, because the file may say it twice and the last line is
 * the one that counts (the parse reports that as a warning). */
bool monitor_rules_set(struct monitor_rules *set,
		const struct monitor_rule *mode);

/* The rule for a screen, or NULL: a screen nobody named is enabled the way
 * wlroots says. `description` is what the screen says about itself (see
 * `monitor_description_format()`), and a line naming the connector wins over one
 * naming the description: the exact name is the one a person can read off the
 * session, and it is the more specific of the two when the file has both. Among
 * description lines the last match wins, as the last line for a name does. */
const struct monitor_rule *monitor_rules_find(const struct monitor_rules *set,
		const char *name, const char *description);

/* What a screen says about itself in one string: wlroots' description when the
 * backend publishes one, else the make, the model and the serial joined with
 * single spaces, with the empty ones left out. The join is here because a config
 * line matches it as a substring and the exact spelling is a rule, not a detail
 * of whichever file happened to call it. */
#define MONITOR_DESCRIPTION_MAX 160
void monitor_description_format(char *buffer, size_t size,
		const char *description, const char *make, const char *model,
		const char *serial);

/* The transform names a `monitor` line takes, and the numbers back. They are
 * `wl_output_transform`'s values, spelled here because this file has no wlroots
 * header — which is the whole point of `lib/monitor`. */
bool monitor_transform_from_name(const char *name, int *transform);
const char *monitor_transform_name(int transform);

/* The refresh rate MONITOR_MODE_CUSTOM asks for, in mHz. */
#define MONITOR_CUSTOM_REFRESH 60000

#endif
