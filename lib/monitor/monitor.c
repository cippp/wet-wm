#include "monitor.h"

#include <ctype.h>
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

/* A `monitor` line with a mode in it. The name is the key, so a second line for
 * the same screen replaces the first: the file's last word is the one that
 * counts, and the parse says so as a warning. */
bool monitor_rules_set(struct monitor_rules *set,
		const struct monitor_rule *mode) {
	if (mode->name[0] == '\0'
			|| strlen(mode->name) >= MONITOR_NAME_MAX) {
		return false;
	}
	for (int i = 0; i < set->count; i++) {
		// A connector and a description are two different keys, even when they
		// read the same: one names a port, the other names a screen
		if (set->list[i].by_description == mode->by_description
				&& strcmp(set->list[i].name, mode->name) == 0) {
			set->list[i] = *mode;
			return true;
		}
	}
	if (set->count == MONITOR_RULES_MAX) {
		return false;
	}
	set->list[set->count++] = *mode;
	return true;
}

/* `haystack` holds `needle`, without case and byte by byte: a description is
 * ASCII (a vendor string with an accent in it is still matched as its bytes), and
 * the alternative is `strcasestr`, which is a GNU extension and not something
 * `lib/monitor` wants to depend on. */
static bool contains_nocase(const char *haystack, const char *needle) {
	if (needle[0] == '\0') {
		return false;
	}
	for (const char *start = haystack; *start != '\0'; start++) {
		const char *a = start;
		const char *b = needle;
		while (*a != '\0' && *b != '\0' && tolower((unsigned char)*a)
				== tolower((unsigned char)*b)) {
			a++;
			b++;
		}
		if (*b == '\0') {
			return true;
		}
	}
	return false;
}

const struct monitor_rule *monitor_rules_find(const struct monitor_rules *set,
		const char *name, const char *description) {
	const struct monitor_rule *by_description = NULL;

	for (int i = 0; i < set->count; i++) {
		const struct monitor_rule *rule = &set->list[i];
		if (!rule->by_description) {
			if (name != NULL && strcmp(rule->name, name) == 0) {
				return rule;
			}
			continue;
		}
		if (description != NULL
				&& contains_nocase(description, rule->name)) {
			// The last line that matches is the one that counts, as it is for a
			// name the file writes twice
			by_description = rule;
		}
	}
	return by_description;
}

void monitor_description_format(char *buffer, size_t size,
		const char *description, const char *make, const char *model,
		const char *serial) {
	size_t length = 0;

	buffer[0] = '\0';
	if (description != NULL && description[0] != '\0') {
		snprintf(buffer, size, "%s", description);
		return;
	}
	const char *parts[] = {make, model, serial};
	for (size_t i = 0; i < sizeof(parts) / sizeof(parts[0]); i++) {
		if (parts[i] == NULL || parts[i][0] == '\0') {
			continue;
		}
		int written = snprintf(buffer + length, length < size ? size - length : 0,
				"%s%s", length > 0 ? " " : "", parts[i]);
		if (written < 0) {
			break;
		}
		length += (size_t)written;
		if (length >= size) {
			// Truncated: a description that does not fit is still a description,
			// and `snprintf` has already put the terminator at the end
			return;
		}
	}
}

/* `wl_output_transform`'s eight values, in its order, spelled the way a config
 * file writes them: the four rotations and the four with the buffer flipped
 * left to right as well. */
static const char *const transform_names[] = {
	"normal", "90", "180", "270",
	"flipped", "flipped-90", "flipped-180", "flipped-270",
};

bool monitor_transform_from_name(const char *name, int *transform) {
	for (size_t i = 0; i < sizeof(transform_names) / sizeof(transform_names[0]);
			i++) {
		if (strcmp(transform_names[i], name) == 0) {
			*transform = (int)i;
			return true;
		}
	}
	return false;
}

const char *monitor_transform_name(int transform) {
	if (transform < 0
			|| (size_t)transform >= sizeof(transform_names) / sizeof(transform_names[0])) {
		return transform_names[0];
	}
	return transform_names[transform];
}
