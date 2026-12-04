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
#include <stdarg.h>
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
	/* NULL is the strict parse: the first line that does not read is the end of
	 * it. A list here is the lenient one: the line is noted and the next one
	 * is read */
	struct conf_errors *errors;
};

/* A line the parse cannot read. Strict answers false with `err` set; lenient
 * writes the message — with the fragment's name in front when the line is not in
 * the file the parse started with, because a line number alone is half an
 * address once a file can include another — and answers true so the next line is
 * read. */
static bool fail(struct parse_context *ctx, int number, char *err,
		size_t errlen, const char *fmt, ...) {
	char message[CONF_ERROR];
	va_list args;
	va_start(args, fmt);
	vsnprintf(message, sizeof(message), fmt, args);
	va_end(args);
	if (ctx->errors == NULL) {
		snprintf(err, errlen, "line %d: %s", number, message);
		return false;
	}
	const char *top = ctx->stack->path[0];
	if (ctx->file != NULL && top != NULL && strcmp(ctx->file, top) != 0) {
		const char *base = strrchr(ctx->file, '/');
		base = base != NULL ? base + 1 : ctx->file;
		conf_errors_note(ctx->errors, "%s: line %d: %s", base, number,
				message);
	} else {
		conf_errors_note(ctx->errors, "line %d: %s", number, message);
	}
	return true;
}

void conf_errors_note(struct conf_errors *errors, const char *fmt, ...) {
	if (errors == NULL) {
		return;
	}
	if (errors->count == CONF_ERRORS) {
		errors->dropped++;
		return;
	}
	va_list args;
	va_start(args, fmt);
	vsnprintf(errors->text[errors->count], CONF_ERROR, fmt, args);
	va_end(args);
	errors->count++;
}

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
 * same callback and the same state. A fragment that does not parse is its own
 * lines' business: each of them is reported where it stands, and an include that
 * cannot be read at all is a message on the line that named it — the rest of the
 * file is read either way. The strict parse stops at the first of them. */
static bool include_parse(const char *value, int number,
		struct parse_context *ctx, char *err, size_t errlen) {
	if (*value == '\0') {
		return fail(ctx, number, err, errlen, "include needs a file name");
	}
	if (ctx->stack->depth >= CONF_INCLUDE_DEPTH) {
		return fail(ctx, number, err, errlen,
				"includes nested more than %d deep", CONF_INCLUDE_DEPTH);
	}
	char path[512];
	if (!include_path(value, ctx->base_dir, path, sizeof(path))) {
		return fail(ctx, number, err, errlen, "include path too long");
	}
	// `realpath` writes a PATH_MAX name, and the stack keeps 512 of it: a path
	// longer than that is one no include line can name anyway
	char full[PATH_MAX];
	char resolved[512];
	if (realpath(path, full) == NULL) {
		// The include is a line of this file, so it is this line that says what
		// is missing — a fragment nobody reads is never silence
		return fail(ctx, number, err, errlen, "cannot open include '%s'",
				value);
	}
	snprintf(resolved, sizeof(resolved), "%.*s", (int)sizeof(resolved) - 1,
			full);
	for (int i = 0; i <= ctx->stack->depth; i++) {
		if (strcmp(ctx->stack->path[i], resolved) == 0) {
			return fail(ctx, number, err, errlen,
					"include '%s' is already being read", value);
		}
	}
	FILE *file = fopen(resolved, "r");
	if (file == NULL) {
		return fail(ctx, number, err, errlen, "cannot open include '%s'",
				value);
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
		.errors = ctx->errors,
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
		return fail(ctx, number, err, errlen, "expected key = value");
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
			return fail(ctx, number, err, errlen, "expected key = value, "
					"or key[subkey] = value");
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
		return fail(ctx, number, err, errlen, "%s", detail);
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
			if (!fail(ctx, number, err, errlen, "too long")) {
				return false;
			}
			// Lenient: the line is skipped whole, or its tail would be read as
			// a line of its own
			int c;
			while ((c = fgetc(file)) != EOF && c != '\n') {
			}
			continue;
		}
		if (!line_parse(line, number, ctx, err, errlen)) {
			return false;
		}
	}
	return true;
}

static bool parse_text(const char *text, bool semicolons, conf_apply apply,
		void *data, struct conf_errors *errors, char *err, size_t errlen) {
	struct parse_stack stack = {0};
	struct parse_context ctx = { .apply = apply, .data = data,
		.base_dir = ".", .file = NULL, .stack = &stack, .errors = errors };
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
			if (!fail(&ctx, number, err, errlen, "too long")) {
				return false;
			}
			p = *end == '\0' ? end : end + 1;
			continue;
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

bool conf_parse_text(const char *text, bool semicolons, conf_apply apply,
		void *data, char *err, size_t errlen) {
	return parse_text(text, semicolons, apply, data, NULL, err, errlen);
}

bool conf_parse_text_lenient(const char *text, bool semicolons,
		conf_apply apply, void *data, struct conf_errors *errors) {
	char err[CONF_ERROR] = "";
	return parse_text(text, semicolons, apply, data, errors, err, sizeof(err));
}

/* The one file reader, with the errors list that decides whether a bad line is
 * the end of the parse (NULL) or a message and the next line (a list). */
static bool parse_file(const char *path, conf_apply apply, void *data,
		struct conf_errors *errors, char *err, size_t errlen) {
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
		.base_dir = base_dir, .file = stack.path[0], .stack = &stack,
		.errors = errors };
	bool ok = file_parse(file, &ctx, err, errlen);
	fclose(file);
	return ok;
}

bool conf_parse_file(const char *path, conf_apply apply, void *data, char *err,
		size_t errlen) {
	return parse_file(path, apply, data, NULL, err, errlen);
}

bool conf_parse_file_lenient(const char *path, conf_apply apply, void *data,
		struct conf_errors *errors) {
	char err[CONF_ERROR] = "";
	return parse_file(path, apply, data, errors, err, sizeof(err));
}
