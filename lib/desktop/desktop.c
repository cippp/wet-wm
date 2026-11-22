/*
 * `firefox` to the `.desktop` file, and its `Exec` to a command line.
 *
 * The search order and the parsing are the Desktop Entry specification's, minus
 * the two things the header says are not done. There is no dependency: the file is
 * read line by line, the group is `[Desktop Entry]`, and the three keys a launcher
 * needs are `Name`, `Exec` and `Icon`.
 */
#include "desktop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* A data directory joined with `applications`: shorter than PATH_MAX, so that
 * the file name appended to it fits and the compiler can see that it does */
#define DESKTOP_DIR_MAX 384

/* The value of a line, from after the `=`: a file saved by an editor that
 * leaves a space there is a file, and the spec trims. */
static const char *value_of(const char *value) {
	while (*value == ' ' || *value == '\t') {
		value++;
	}
	return value;
}

static void copy_field(char *out, size_t outlen, const char *value) {
	size_t len = strlen(value);
	// Trimmed at the end too: only the value is copied, and the newline went
	// with the line
	while (len > 0 && (value[len - 1] == ' ' || value[len - 1] == '\t'
			|| value[len - 1] == '\r' || value[len - 1] == '\n')) {
		len--;
	}
	if (len >= outlen) {
		len = outlen - 1;
	}
	memcpy(out, value, len);
	out[len] = '\0';
}

/* One file, into `entry`: 1 when it is an entry, 0 when it says `Hidden=true` and
 * is a file that is not installed (the caller keeps looking, as the
 * specification does), -1 with `err` when it has no `[Desktop Entry]` group or no
 * `Exec=` in it. */
static int file_parse(FILE *file, const char *path, struct desktop_entry *entry,
		char *err, size_t errlen) {
	char line[1024];
	bool in_group = false;
	bool saw_group = false;
	bool hidden = false;
	entry->name[0] = '\0';
	entry->exec[0] = '\0';
	entry->icon[0] = '\0';
	entry->terminal = false;

	while (fgets(line, sizeof(line), file) != NULL) {
		char *text = line;
		while (*text == ' ' || *text == '\t') {
			text++;
		}
		if (*text == '#' || *text == '\n' || *text == '\r'
				|| *text == '\0') {
			continue;
		}
		if (*text == '[') {
			char *close = strchr(text, ']');
			if (close == NULL) {
				continue;
			}
			*close = '\0';
			// After the first group nothing else in the file is a launcher's:
			// `[Desktop Action new-window]` has its own `Exec`, and it is not
			// the one the icon starts
			if (saw_group) {
				break;
			}
			in_group = strcmp(text + 1, "Desktop Entry") == 0;
			saw_group = true;
			continue;
		}
		if (!in_group) {
			continue;
		}
		char *equals = strchr(text, '=');
		if (equals == NULL) {
			continue;
		}
		*equals = '\0';
		const char *key = text;
		const char *value = value_of(equals + 1);
		// `Name[ro]` is another language's name: not this one's answer, and not
		// an unknown key either
		if (strchr(key, '[') != NULL) {
			continue;
		}
		if (strcmp(key, "Name") == 0) {
			copy_field(entry->name, sizeof(entry->name), value);
		} else if (strcmp(key, "Exec") == 0) {
			copy_field(entry->exec, sizeof(entry->exec), value);
		} else if (strcmp(key, "Icon") == 0) {
			copy_field(entry->icon, sizeof(entry->icon), value);
		} else if (strcmp(key, "Terminal") == 0) {
			entry->terminal = strncmp(value, "true", 4) == 0;
		} else if (strcmp(key, "Hidden") == 0) {
			hidden = strncmp(value, "true", 4) == 0;
		}
	}

	if (!saw_group || entry->exec[0] == '\0') {
		snprintf(err, errlen, "%s: no [Desktop Entry] with an Exec", path);
		return -1;
	}
	if (hidden) {
		return 0;
	}
	if (entry->name[0] == '\0') {
		// A file may leave `Name` out: the specification says the id is then the
		// name, which is the one thing on the bar a person can read
		snprintf(entry->name, sizeof(entry->name), "%s", entry->id);
	}
	return 1;
}

/* `firefox` and `firefox.desktop` are the same entry: the file name is the id. */
static void id_strip(const char *id, char *out, size_t outlen) {
	size_t len = strlen(id);
	const char *suffix = ".desktop";
	size_t suffix_len = strlen(suffix);
	if (len > suffix_len && strcmp(id + len - suffix_len, suffix) == 0) {
		len -= suffix_len;
	}
	if (len >= outlen) {
		len = outlen - 1;
	}
	memcpy(out, id, len);
	out[len] = '\0';
}

/* `base/applications`, or false when it does not fit: the XDG variables come
 * from the environment and are not trusted with a length */
static bool join_applications(char *out, size_t outlen, const char *base) {
	static const char suffix[] = "/applications";
	size_t len = strlen(base);
	if (len + sizeof(suffix) >= outlen) {
		return false;
	}
	memcpy(out, base, len);
	snprintf(out + len, outlen - len, "%s", suffix);
	return true;
}

/* The `applications` directories, in the order the specification gives them:
 * `$XDG_DATA_HOME`, then `$XDG_DATA_DIRS` with its default, then `/usr/share`,
 * which the default already names and which a file may have left out.
 *
 * `$XDG_DATA_HOME` is `$HOME/.local/share` when it is not set, and that default
 * is not an optimisation: the entries a person writes for themselves live in
 * `~/.local/share/applications`, and a session that does not export the
 * variable — a terminal started by a session manager often does not — had those
 * files invisible while the ones in `/usr/share` worked, which reads as "the bar
 * does not want my entry". */
static int data_dirs(char dirs[16][DESKTOP_DIR_MAX]) {
	int count = 0;
	const char *home = getenv("XDG_DATA_HOME");
	char home_default[PATH_MAX];
	if (home == NULL || *home == '\0') {
		const char *user = getenv("HOME");
		if (user != NULL && *user != '\0'
				&& snprintf(home_default, sizeof(home_default), "%s/.local/share",
					user) < (int)sizeof(home_default)) {
			home = home_default;
		}
	}
	if (home != NULL && *home != '\0' && count < 16
			&& join_applications(dirs[count], DESKTOP_DIR_MAX, home)) {
		count++;
	}
	const char *env = getenv("XDG_DATA_DIRS");
	const char *list = (env != NULL && *env != '\0') ? env
		: "/usr/local/share:/usr/share";
	const char *p = list;
	while (*p != '\0' && count < 16) {
		const char *end = strchr(p, ':');
		size_t len = end == NULL ? strlen(p) : (size_t)(end - p);
		if (len > 0) {
			char base[PATH_MAX];
			if (len >= sizeof(base)) {
				len = sizeof(base) - 1;
			}
			memcpy(base, p, len);
			base[len] = '\0';
			if (join_applications(dirs[count], DESKTOP_DIR_MAX, base)) {
				count++;
			}
		}
		p = end == NULL ? p + len : end + 1;
	}
	return count;
}

bool desktop_find(const char *id, struct desktop_entry *out, char *err,
		size_t errlen) {
	if (id == NULL || *id == '\0') {
		snprintf(err, errlen, "no name to look for");
		return false;
	}
	char name[DESKTOP_ID_MAX];
	id_strip(id, name, sizeof(name));
	if (name[0] == '\0') {
		snprintf(err, errlen, "no name to look for");
		return false;
	}

	char dirs[16][DESKTOP_DIR_MAX];
	int count = data_dirs(dirs);
	for (int i = 0; i < count; i++) {
		char path[PATH_MAX];
		snprintf(path, sizeof(path), "%s/%s.desktop", dirs[i], name);
		FILE *file = fopen(path, "r");
		if (file == NULL) {
			continue;
		}
		struct desktop_entry entry;
		memset(&entry, 0, sizeof(entry));
		snprintf(entry.id, sizeof(entry.id), "%s", name);
		snprintf(entry.path, sizeof(entry.path), "%s", path);
		char detail[DESKTOP_MESSAGE_MAX] = "";
		int status = file_parse(file, path, &entry, detail, sizeof(detail));
		fclose(file);
		if (status < 0) {
			snprintf(err, errlen, "%s", detail);
			return false;
		}
		if (status == 0) {
			// Still on disk, and it says it is not installed: the next
			// directory is the answer, as it would be if the file were gone
			continue;
		}
		*out = entry;
		return true;
	}
	snprintf(err, errlen, "no %s.desktop in the data directories", name);
	return false;
}

/* The field codes of `Exec`, which are one letter each and mean "a file the
 * launcher has": the whole table, so the clean-up does not depend on which ones a
 * file happens to use. Nothing here is an argument a program reads, so the code
 * and the character before it go. */
static bool is_field_code(char c) {
	return strchr("fFuUdDnNickvm", c) != NULL;
}

bool desktop_command(const struct desktop_entry *entry, char *out,
		size_t outlen) {
	size_t used = 0;
	bool space = true;      // the start of the line is not a space to write
	for (const char *p = entry->exec; *p != '\0'; p++) {
		if (*p == '%') {
			if (p[1] == '%') {
				if (used + 1 >= outlen) {
					return false;
				}
				// `%%` is a literal per cent, and it is glued to what surrounds
				// it, so the space bookkeeping does not apply
				out[used++] = '%';
				space = false;
				p++;
				continue;
			}
			if (is_field_code(p[1])) {
				p++;
				continue;
			}
			// A `%` the table does not name stays as it is: a program that
			// wants one can be handed one
		}
		if (*p == ' ' || *p == '\t') {
			space = true;
			continue;
		}
		if (space && used > 0) {
			if (used + 1 >= outlen) {
				return false;
			}
			out[used++] = ' ';
		}
		if (used + 1 >= outlen) {
			return false;
		}
		out[used++] = *p;
		space = false;
	}
	out[used] = '\0';
	return used > 0;
}
