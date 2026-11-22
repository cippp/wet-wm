/*
 * The syntax half of the config parser: a line of `key = value` in, a split and
 * trimmed entry out. Nothing here knows a key name — the entry goes to the
 * callback the consumer passed, and that is where the vocabulary lives. The one
 * word this file does know is `include`, because it is a directive of the format
 * and not a setting: it says "the lines of another file come here" and has no
 * value the consumer would ever see.
 */
/* `realpath` is the one call here that the strict POSIX set hides: the file is
 * resolved so a chain that names the same file twice is caught, and the round
 * trip is what catches it */
#define _DEFAULT_SOURCE 1

#include "conf.h"

#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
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

/* The files being read, from the one that was named down to the one on screen,
 * by resolved path: an `include` that names a file already in the chain is a
 * circle, and saying so is a better message than a depth that runs out. It is
 * one stack for the whole parse — `CONF_INCLUDE_DEPTH + 1` entries, the named
 * file at the bottom */
struct parse_stack {
	int depth;
	char path[CONF_INCLUDE_DEPTH + 1][512];
};

/* What one file — and the files it includes — is parsed with. `base_dir` is the
 * directory of *this* file, which is what a relative `include` in it is resolved
 * against: `include output.conf` has to mean the file next to the one that says
 * it, from any shell. `file` is the path the entries report. */
struct parse_context {
	conf_apply apply;
	void *data;
	const char *base_dir;
	const char *file;
	struct parse_stack *stack;
};

/* The directory of `path`, in `out`: everything up to the last `/`. A path with
 * no `/` is in the current directory, and `/x` is in `/`. */
static void path_dirname(const char *path, char *out, size_t outlen) {
	const char *slash = strrchr(path, '/');
	if (slash == NULL) {
		snprintf(out, outlen, ".");
	} else if (slash == path) {
		snprintf(out, outlen, "/");
	} else {
		size_t len = (size_t)(slash - path);
		if (len >= outlen) {
			len = outlen - 1;
		}
		memcpy(out, path, len);
		out[len] = '\0';
	}
}

/* The path an `include` line names: `~` is the home directory, an absolute path
 * is itself, anything else is under `base_dir`. Answers false only when it does
 * not fit. */
static bool include_path(const char *value, const char *base_dir, char *out,
		size_t outlen) {
	int written;
	if (value[0] == '~' && (value[1] == '/' || value[1] == '\0')) {
		const char *home = getenv("HOME");
		if (home == NULL) {
			home = "";
		}
		written = snprintf(out, outlen, "%s%s", home, value + 1);
	} else if (value[0] == '/') {
		written = snprintf(out, outlen, "%s", value);
	} else {
		written = snprintf(out, outlen, "%s/%s", base_dir, value);
	}
	return written >= 0 && (size_t)written < outlen;
}

static bool file_parse(FILE *file, struct parse_context *ctx, char *err,
		size_t errlen);

/* `include = path`: the file is read here, in the place the line stands, with the
 * same callback and the same state. A file that does not parse fails the line
 * that named it, which fails the file that has the line — the rule that a file
 * which does not parse is not applied at all covers the rest. */
static bool include_parse(const char *value, int number,
		struct parse_context *ctx, char *err, size_t errlen) {
	if (*value == '\0') {
		snprintf(err, errlen, "line %d: include needs a file name", number);
		return false;
	}
	if (ctx->stack->depth >= CONF_INCLUDE_DEPTH) {
		snprintf(err, errlen, "line %d: includes nested more than %d deep",
				number, CONF_INCLUDE_DEPTH);
		return false;
	}
	char path[512];
	if (!include_path(value, ctx->base_dir, path, sizeof(path))) {
		snprintf(err, errlen, "line %d: include path too long", number);
		return false;
	}
	// `realpath` writes a PATH_MAX name, and the stack keeps 512 of it: a path
	// longer than that is one no include line can name anyway
	char full[PATH_MAX];
	char resolved[512];
	if (realpath(path, full) == NULL) {
		// The include is a line of this file, so it is this file that cannot be
		// applied — a missing fragment is never silence
		snprintf(err, errlen, "line %d: cannot open include '%s'", number,
				value);
		return false;
	}
	snprintf(resolved, sizeof(resolved), "%.*s", (int)sizeof(resolved) - 1,
			full);
	for (int i = 0; i <= ctx->stack->depth; i++) {
		if (strcmp(ctx->stack->path[i], resolved) == 0) {
			snprintf(err, errlen, "line %d: include '%s' is already being "
					"read", number, value);
			return false;
		}
	}
	FILE *file = fopen(resolved, "r");
	if (file == NULL) {
		snprintf(err, errlen, "line %d: cannot open include '%s'", number,
				value);
		return false;
	}
	ctx->stack->depth += 1;
	snprintf(ctx->stack->path[ctx->stack->depth],
			sizeof(ctx->stack->path[0]), "%.*s",
			(int)sizeof(ctx->stack->path[0]) - 1, resolved);
	char base_dir[512];
	path_dirname(resolved, base_dir, sizeof(base_dir));
	struct parse_context inner = {
		.apply = ctx->apply,
		.data = ctx->data,
		.base_dir = base_dir,
		.file = resolved,
		.stack = ctx->stack,
	};
	char nested[256] = "";
	bool ok = file_parse(file, &inner, nested, sizeof(nested));
	fclose(file);
	ctx->stack->depth -= 1;
	if (!ok) {
		// The top of the chain names the include line and the line that failed
		// inside the fragment. Deeper than that the message is passed up as it
		// is: every level would add a prefix, and the last one is the one a
		// person needs — the depth is what keeps that bounded, and a chain that
		// runs past it says so at the point that ran past it
		if (ctx->stack->depth == 0) {
			snprintf(err, errlen, "line %d: include '%s': %s", number, value,
					nested);
		} else {
			snprintf(err, errlen, "%s", nested);
		}
	}
	return ok;
}

/* One line, trimmed, with its key and its value split. `line` is a copy the
 * caller owns and this mutates it: the entry's strings point into it. */
static bool line_parse(char *line, int number, struct parse_context *ctx,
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

	// The format's one directive: the file named here is read in this place, so
	// the keys of a fragment are the keys of the file that includes it, in order
	if (subkey == NULL && strcmp(key, "include") == 0) {
		return include_parse(value, number, ctx, err, errlen);
	}

	struct conf_entry entry = {
		.number = number,
		.key = key,
		.subkey = subkey,
		.value = value,
		.file = ctx->file,
	};
	char detail[256] = "";
	if (!ctx->apply(&entry, ctx->data, detail, sizeof(detail))) {
		snprintf(err, errlen, "line %d: %s", number, detail);
		return false;
	}
	return true;
}

/* Every line of an open file, and every line of the files it includes. */
static bool file_parse(FILE *file, struct parse_context *ctx, char *err,
		size_t errlen) {
	char line[512];
	int number = 0;
	while (fgets(line, sizeof(line), file) != NULL) {
		number++;
		if (strchr(line, '\n') == NULL && !feof(file)) {
			snprintf(err, errlen, "line %d: too long", number);
			return false;
		}
		if (!line_parse(line, number, ctx, err, errlen)) {
			return false;
		}
	}
	return true;
}

bool conf_parse_text(const char *text, bool semicolons, conf_apply apply,
		void *data, char *err, size_t errlen) {
	struct parse_stack stack = {0};
	struct parse_context ctx = { .apply = apply, .data = data,
		.base_dir = ".", .file = NULL, .stack = &stack };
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
		if (!line_parse(line, number, &ctx, err, errlen)) {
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
	char base_dir[512];
	path_dirname(path, base_dir, sizeof(base_dir));
	// The bottom of the stack: the file that was named, by resolved path, so a
	// fragment that includes it back is a circle and not a chain
	struct parse_stack stack = {0};
	char full[PATH_MAX];
	if (realpath(path, full) == NULL) {
		snprintf(stack.path[0], sizeof(stack.path[0]), "%.*s",
				(int)sizeof(stack.path[0]) - 1, path);
	} else {
		snprintf(stack.path[0], sizeof(stack.path[0]), "%.*s",
				(int)sizeof(stack.path[0]) - 1, full);
	}
	struct parse_context ctx = { .apply = apply, .data = data,
		.base_dir = base_dir, .file = stack.path[0], .stack = &stack };
	bool ok = file_parse(file, &ctx, err, errlen);
	fclose(file);
	return ok;
}
