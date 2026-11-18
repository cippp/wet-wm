/*
 * The rules of `monitor <name> off`, without a compositor.
 *
 * This is the test the split in `lib/monitor` exists for: the last-screen guard,
 * the set of names and the mode a screen comes back with are decisions, so they
 * are checked here in milliseconds instead of through a headless output that has
 * to draw a frame first. `test/monitor_off.py` still covers the side effects —
 * the DPMS commit, the layout, the panel coming back — and this one covers the
 * cases that scenario cannot reach: a set that is full, a name that is not in it,
 * a screen with no mode at all.
 */

#include "monitor.h"

#include <stdio.h>
#include <string.h>

static int failures;

#define CHECK(what, condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "monitor: %s\n", what); \
		failures++; \
	} \
} while (0)

static void test_names(void) {
	struct monitor_names set = {0};

	CHECK("an empty set has nothing", !monitor_names_has(&set, "eDP-1"));

	CHECK("a name goes in", monitor_names_set(&set, "eDP-1", true));
	CHECK("the name is in the set", monitor_names_has(&set, "eDP-1"));
	CHECK("one name, one entry", set.count == 1);

	// The same request twice is not two entries: the config has a line and the
	// channel a command, and both can name the same screen
	CHECK("a name already in the set is accepted", monitor_names_set(&set,
			"eDP-1", true));
	CHECK("the second request does not duplicate", set.count == 1);

	CHECK("a second name goes in", monitor_names_set(&set, "HDMI-A-1", true));
	CHECK("two names", set.count == 2);

	// Removing takes the last one into the hole, so the order is not a promise —
	// what is promised is that the *other* name is still there
	CHECK("one name comes out", monitor_names_set(&set, "eDP-1", false));
	CHECK("the name is gone", !monitor_names_has(&set, "eDP-1"));
	CHECK("the other one stays", monitor_names_has(&set, "HDMI-A-1"));
	CHECK("one name left", set.count == 1);

	// Forgetting a name that is not there is the state the caller asked for
	CHECK("forgetting an absent name is accepted", monitor_names_set(&set,
			"DP-9", false));
	CHECK("nothing was added", set.count == 1);

	struct monitor_names full = {0};
	char name[MONITOR_NAME_MAX];
	for (int i = 0; i < MONITOR_NAMES_MAX; i++) {
		snprintf(name, sizeof(name), "OUT-%d", i);
		CHECK("filling the set", monitor_names_set(&full, name, true));
	}
	CHECK("the set is full", full.count == MONITOR_NAMES_MAX);
	CHECK("one more is refused", !monitor_names_set(&full, "OUT-extra", true));
	CHECK("the refused name is not in it", !monitor_names_has(&full,
			"OUT-extra"));
	CHECK("the set did not grow", full.count == MONITOR_NAMES_MAX);
	// ...and a name that is already in a full set is still accepted, because
	// nothing has to be added
	snprintf(name, sizeof(name), "OUT-0");
	CHECK("a name in a full set is accepted", monitor_names_set(&full, name,
			true));

	// A name that would not fit is refused rather than cut: a truncated name
	// would match nothing, or the wrong output
	char too_long[MONITOR_NAME_MAX + 8];
	memset(too_long, 'x', sizeof(too_long) - 1);
	too_long[sizeof(too_long) - 1] = '\0';
	struct monitor_names room = {0};
	CHECK("an overlong name is refused", !monitor_names_set(&room, too_long,
			true));
	CHECK("nothing was recorded", room.count == 0);
}

static void test_guard(void) {
	CHECK("the only screen stays on", monitor_off_refused(1));
	CHECK("no screen at all is not a reason to switch one off",
			monitor_off_refused(0));
	CHECK("two screens: one may go", !monitor_off_refused(2));
	CHECK("three screens: one may go", !monitor_off_refused(3));
}

static void test_revive(void) {
	CHECK("nothing drawing, one off: it comes back",
			monitor_should_revive(0, true));
	CHECK("nothing drawing, none off: nothing to bring back",
			!monitor_should_revive(0, false));
	CHECK("something drawing: the off panel stays off",
			!monitor_should_revive(1, true));
}

static void test_mode(void) {
	// A panel coming back from `monitor off` keeps the mode it had
	CHECK("a mode and a rate: keep it",
			monitor_mode_for(true, 1920, 1080, 60000) == MONITOR_MODE_KEEP);
	// A panel that came back on a cable: wlroots refuses to enable a zero mode
	CHECK("no mode: ask for the preferred one",
			monitor_mode_for(false, 0, 0, 0) == MONITOR_MODE_PREFERRED);
	// ...but a size with no current mode is a headless output, not a panel that
	// came back on a cable: headless has no modes at all, so a preferred one
	// would be a no-op, and what it needs is the custom rate below
	CHECK("no mode but a size: the custom rate, not a preferred mode",
			monitor_mode_for(false, 1920, 1080, 0) == MONITOR_MODE_CUSTOM);
	// A nested output takes its mode from the compositor above, which may report
	// no refresh at all: GTK4 dies on the division, so the rate is set here
	CHECK("a mode with no rate: a custom 60 Hz",
			monitor_mode_for(true, 1920, 1080, 0) == MONITOR_MODE_CUSTOM);
	// A current mode is what "keep" means, whatever the width says: there is a
	// mode to commit, so nothing is asked for
	CHECK("a current mode with no size: keep it",
			monitor_mode_for(true, 0, 0, 0) == MONITOR_MODE_KEEP);
	CHECK("the custom rate is 60 Hz", MONITOR_CUSTOM_REFRESH == 60000);
}

/* What a `monitor` line with a mode in it is: a rule per name, the last line for
 * a name winning, and a set that says no when it is full. */
static void test_rules(void) {
	struct monitor_rules set = {0};
	struct monitor_rule rule = {0};

	snprintf(rule.name, sizeof(rule.name), "HEADLESS-1");
	rule.width = 640;
	rule.height = 480;
	rule.scale = 2;
	rule.transform = 1;
	CHECK("a rule is recorded", monitor_rules_set(&set, &rule));
	CHECK("a name with a rule is found",
			monitor_rules_find(&set, "HEADLESS-1", NULL) != NULL);
	CHECK("a name without one is NULL",
			monitor_rules_find(&set, "DP-1", NULL) == NULL);

	// The file may name a screen twice, and the parse warns: the last line is
	// the one that counts, and the set holds one rule per name
	rule.width = 1280;
	CHECK("a second line for the same screen is taken",
			monitor_rules_set(&set, &rule));
	CHECK("one rule per name", set.count == 1);
	CHECK("the last line wins",
			monitor_rules_find(&set, "HEADLESS-1", NULL)->width == 1280);

	// A truncated name would match nothing, or the wrong screen
	struct monitor_rule long_name = {0};
	memset(long_name.name, 'x', MONITOR_NAME_MAX);
	CHECK("a name that does not fit is refused",
			!monitor_rules_set(&set, &long_name));

	struct monitor_rules full = {0};
	for (int i = 0; i < MONITOR_RULES_MAX; i++) {
		struct monitor_rule one = {0};
		snprintf(one.name, sizeof(one.name), "OUT-%d", i);
		CHECK("a rule fits", monitor_rules_set(&full, &one));
	}
	struct monitor_rule extra = {0};
	snprintf(extra.name, sizeof(extra.name), "OUT-extra");
	CHECK("a new name in a full set is refused",
			!monitor_rules_set(&full, &extra));

	// A description and a connector are two keys: a line may name both, and the
	// connector's is the one that wins, because it is the more specific of the
	// two and the one a person reads off the session
	struct monitor_rules both = {0};
	struct monitor_rule described = {0};
	described.by_description = true;
	snprintf(described.name, sizeof(described.name), "Dell U2720Q");
	described.width = 2560;
	described.height = 1440;
	CHECK("a description rule is recorded", monitor_rules_set(&both, &described));
	struct monitor_rule connector = {0};
	snprintf(connector.name, sizeof(connector.name), "DP-1");
	connector.width = 1920;
	connector.height = 1080;
	CHECK("a connector rule for the same text is another key",
			monitor_rules_set(&both, &connector) && both.count == 2);
	CHECK("the description matches a screen that says it",
			monitor_rules_find(&both, "DP-2", "Dell Inc. DELL U2720Q 5C2N")->width
				== 2560);
	// Without case: a config line is written by a person and the description is
	// written by the panel
	CHECK("the description matches without case",
			monitor_rules_find(&both, "DP-2", "dell u2720q") != NULL);
	CHECK("a screen that says neither is NULL",
			monitor_rules_find(&both, "DP-2", "HP E24") == NULL);
	CHECK("the connector wins when both match",
			monitor_rules_find(&both, "DP-1", "Dell U2720Q")->width == 1920);
	CHECK("a description rule is not found by its text as a name",
			monitor_rules_find(&both, "Dell U2720Q", NULL) == NULL);
	// Empty needles match every screen, which is not a rule: it is a line with a
	// typo that the parse refuses, and the lookup says no as well
	struct monitor_rules empty = {0};
	struct monitor_rule blank = {0};
	blank.by_description = true;
	CHECK("an empty description is refused",
			!monitor_rules_set(&empty, &blank));
}

/* What a screen says about itself: wlroots' description, else the three fields
 * joined, with the empty ones out. */
static void test_description(void) {
	char buffer[MONITOR_DESCRIPTION_MAX];

	monitor_description_format(buffer, sizeof(buffer), "Headless output 2",
		"ignored", "ignored", "ignored");
	CHECK("the description is the description",
			strcmp(buffer, "Headless output 2") == 0);
	monitor_description_format(buffer, sizeof(buffer), NULL, "Dell Inc.",
		"DELL U2720Q", "5C2N");
	CHECK("no description: make, model and serial",
			strcmp(buffer, "Dell Inc. DELL U2720Q 5C2N") == 0);
	monitor_description_format(buffer, sizeof(buffer), NULL, NULL, "U2720Q",
		NULL);
	CHECK("a missing field leaves no double space",
			strcmp(buffer, "U2720Q") == 0);
	monitor_description_format(buffer, sizeof(buffer), "", NULL, NULL, NULL);
	CHECK("nothing known is an empty string", buffer[0] == '\0');
	monitor_description_format(buffer, 8, NULL, "Dell Inc.", "DELL U2720Q",
		NULL);
	CHECK("a description that does not fit is cut, not overflowed",
			strlen(buffer) < 8);
}

/* The transform names are `wl_output_transform`'s values, spelled: the four
 * rotations and the four that also flip the buffer. */
static void test_transforms(void) {
	int transform = -1;

	CHECK("normal is 0",
			monitor_transform_from_name("normal", &transform) && transform == 0);
	CHECK("90 is 1",
			monitor_transform_from_name("90", &transform) && transform == 1);
	CHECK("270 is 3",
			monitor_transform_from_name("270", &transform) && transform == 3);
	CHECK("flipped-180 is 6",
			monitor_transform_from_name("flipped-180", &transform)
			&& transform == 6);
	CHECK("a name nobody has is refused",
			!monitor_transform_from_name("sideways", &transform));
	CHECK("the names go back", strcmp(monitor_transform_name(1), "90") == 0);
	CHECK("a number nobody has is normal",
			strcmp(monitor_transform_name(-1), "normal") == 0
			&& strcmp(monitor_transform_name(8), "normal") == 0);
}

int main(void) {
	test_names();
	test_guard();
	test_revive();
	test_mode();
	test_rules();
	test_description();
	test_transforms();

	if (failures != 0) {
		fprintf(stderr, "monitor: %d check(s) failed\n", failures);
		return 1;
	}
	printf("monitor: the names, the last-screen guard, the revive, the mode and "
			"the line's names are the rules the WM applies\n");
	return 0;
}
