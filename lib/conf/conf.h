/*
 * The config file's syntax, and nothing about what is in it: lines, comments,
 * the first `=`, the `key[subkey]` and `key subkey` forms, and the errors that
 * name the line. A consumer brings the keys.
 *
 * This is the half of the parser that has no vocabulary: it does not know a
 * single key name, a namespace, or what a value means. `lib/config` is the
 * consumer that does — it hands down a callback and the table decides.
 */
#ifndef WET_CONF_H
#define WET_CONF_H

#include <stdbool.h>
#include <stddef.h>

/* One entry of the file, split and trimmed. `subkey` is NULL when the line wrote
 * none, and the three strings point into the line buffer the engine read them
 * from: a consumer that needs them later copies them. */
struct conf_entry {
	int number;
	char *key;
	char *subkey;
	const char *value;
};

/* What the consumer does with an entry. `err` is the message; the engine puts
 * the line in front of it, so a callback says "unknown key 'x'" and the file
 * says "line 3: unknown key 'x'". */
typedef bool (*conf_apply)(struct conf_entry *entry, void *data, char *err,
		size_t errlen);

/* A line, trimmed: the spaces and tabs at both ends gone, the newline too. The
 * buffer belongs to the caller and is mutated. */
char *conf_trim(char *text);

/* How many `include` lines deep a file may go. A chain that runs past this is
 * almost certainly a file that includes itself, so it is an error that names the
 * line and not a stack that runs out. */
#define CONF_INCLUDE_DEPTH 8

/* Every entry of `text`, one per line — and a `;` ends one too when `semicolons`
 * is set, which is the one-line form `WET_CONFIG` takes. Stops at the first
 * entry that does not parse and answers false with `err` naming the line. */
bool conf_parse_text(const char *text, bool semicolons, conf_apply apply,
		void *data, char *err, size_t errlen);

/* The same, from a file, line by line. A line that does not fit is an error of
 * its own. The file's one directive, `include = path`, is followed here: the
 * named file is read in the place the line stands, with the same callback and
 * state, and a relative path is resolved against the directory of `path` — the
 * file at the top of the chain, whatever includes it. A missing include is an
 * error of the line that named it. */
bool conf_parse_file(const char *path, conf_apply apply, void *data, char *err,
		size_t errlen);

#endif // WET_CONF_H
