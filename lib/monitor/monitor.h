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
 * optionally the scale and the transform. A name with no line at all is the
 * wlroots answer (preferred), which is what `monitor_mode_for()` gives.
 *
 * It is a rule and not a state, for the same reason the off set is: it is what
 * the file says, it is matched by name when the screen is enabled, and it does
 * not change because somebody set a mode with `wlr-randr` — the next `reload` or
 * the next replug puts the file's answer back. */
struct monitor_rule {
	char name[MONITOR_NAME_MAX];
	// The mode: a size, and a refresh rate in mHz. A zero refresh rate means
	// "the one the screen already has for that size", which is what a panel
	// knows and a config line does not
	int width, height, refresh;
	// 0 means "as it is", -1 too: a line may name only a mode
	double scale;
	int transform;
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
 * wlroots says. */
const struct monitor_rule *monitor_rules_find(const struct monitor_rules *set,
		const char *name);

/* The transform names a `monitor` line takes, and the numbers back. They are
 * `wl_output_transform`'s values, spelled here because this file has no wlroots
 * header — which is the whole point of `lib/monitor`. */
bool monitor_transform_from_name(const char *name, int *transform);
const char *monitor_transform_name(int transform);

/* The refresh rate MONITOR_MODE_CUSTOM asks for, in mHz. */
#define MONITOR_CUSTOM_REFRESH 60000

#endif
