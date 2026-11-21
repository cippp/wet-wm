/*
 * The syntax half of the config parser: a line of `key = value` in, a split and
 * trimmed entry out. Nothing here knows a key name — the entry goes to the
 * callback the consumer passed, and that is where the vocabulary lives.
 */
#include "conf.h"

#include <stdio.h>
#include <string.h>

char *conf_trim(char *text) {
	while (*text == ' ' || *text == '\t') {
		text++;
	}
	size_t len = strlen(text);
	while (len > 0 && (text[len - 1] == ' ' || text[len - 1] == '\t'
			|| text[len - 1] == '\n' || text[len - 1] == '\r')) {
		text[--len] = '\0';
	}
	return text;
}

/* One line, trimmed, with its key and its value split. `line` is a copy the
 * caller owns and this mutates it: the entry's strings point into it. */
static bool line_parse(char *line, int number, conf_apply apply, void *data,
		char *err, size_t errlen) {
	char *text = conf_trim(line);
	if (*text == '\0' || *text == '#') {
		return true;
	}

	char *equals = strchr(text, '=');
	if (equals == NULL) {
		snprintf(err, errlen, "line %d: expected key = value", number);
		return false;
	}
	*equals = '\0';
	char *key = conf_trim(text);
	char *value = conf_trim(equals + 1);

	// The two ways a subkey is written: `bind[Super+Return]`, which is the one a
	// chord takes, and `bind Super+Return`, which is what the file has always
	// taken for the indexed keys
	char *subkey = NULL;
	char *bracket = strchr(key, '[');
	if (bracket != NULL) {
		*bracket = '\0';
		char *close = strchr(bracket + 1, ']');
		if (close == NULL || close[1] != '\0') {
			snprintf(err, errlen, "line %d: expected key = value, or "
					"key[subkey] = value", number);
			return false;
		}
		*close = '\0';
		subkey = bracket + 1;
	} else {
		char *space = strchr(key, ' ');
		if (space != NULL) {
			*space = '\0';
			subkey = conf_trim(space + 1);
			if (*subkey == '\0') {
				subkey = NULL;
			}
		}
	}

	struct conf_entry entry = {
		.number = number,
		.key = key,
		.subkey = subkey,
		.value = value,
	};
	char detail[256] = "";
	if (!apply(&entry, data, detail, sizeof(detail))) {
		snprintf(err, errlen, "line %d: %s", number, detail);
		return false;
	}
	return true;
}

bool conf_parse_text(const char *text, bool semicolons, conf_apply apply,
		void *data, char *err, size_t errlen) {
	char line[512];
	const char *p = text;
	int number = 0;
	while (*p != '\0') {
		const char *end = p;
		while (*end != '\0' && *end != '\n'
				&& !(semicolons && *end == ';')) {
			end++;
		}
		size_t len = (size_t)(end - p);
		number++;
		if (len >= sizeof(line)) {
			snprintf(err, errlen, "line %d: too long", number);
			return false;
		}
		memcpy(line, p, len);
		line[len] = '\0';
		if (!line_parse(line, number, apply, data, err, errlen)) {
			return false;
		}
		p = *end == '\0' ? end : end + 1;
	}
	return true;
}

bool conf_parse_file(const char *path, conf_apply apply, void *data, char *err,
		size_t errlen) {
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		snprintf(err, errlen, "cannot open %s", path);
		return false;
	}
	char line[512];
	int number = 0;
	bool ok = true;
	while (fgets(line, sizeof(line), file) != NULL) {
		number++;
		if (strchr(line, '\n') == NULL && !feof(file)) {
			snprintf(err, errlen, "line %d: too long", number);
			ok = false;
			break;
		}
		if (!line_parse(line, number, apply, data, err, errlen)) {
			ok = false;
			break;
		}
	}
	fclose(file);
	return ok;
}
