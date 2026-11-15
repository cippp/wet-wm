#include "monitor.h"

#include <stdio.h>
#include <string.h>

bool monitor_names_has(const struct monitor_names *set, const char *name) {
	for (int i = 0; i < set->count; i++) {
		if (strcmp(set->names[i], name) == 0) {
			return true;
		}
	}
	return false;
}

bool monitor_names_set(struct monitor_names *set, const char *name, bool off) {
	int index = -1;
	for (int i = 0; i < set->count; i++) {
		if (strcmp(set->names[i], name) == 0) {
			index = i;
			break;
		}
	}
	if (off) {
		if (index >= 0) {
			return true;
		}
		if (set->count >= MONITOR_NAMES_MAX) {
			return false;
		}
		if (strlen(name) >= MONITOR_NAME_MAX) {
			return false;
		}
		snprintf(set->names[set->count++], MONITOR_NAME_MAX, "%s", name);
		return true;
	}
	if (index < 0) {
		return true;
	}
	// The last name takes the hole, through a copy: both strings live in the
	// same array, and a strcpy would read what it just overwrote
	char last[MONITOR_NAME_MAX];
	snprintf(last, sizeof(last), "%s", set->names[--set->count]);
	snprintf(set->names[index], MONITOR_NAME_MAX, "%s", last);
	return true;
}

bool monitor_off_refused(int active) {
	return active <= 1;
}

bool monitor_should_revive(int active, bool has_off) {
	return active <= 0 && has_off;
}

enum monitor_mode monitor_mode_for(bool has_mode, int width, int height,
		int refresh) {
	if (!has_mode && width == 0) {
		return MONITOR_MODE_PREFERRED;
	}
	if (refresh == 0 && width > 0 && height > 0) {
		return MONITOR_MODE_CUSTOM;
	}
	return MONITOR_MODE_KEEP;
}
