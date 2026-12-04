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
	/* The file this line was read from, or NULL for text a caller handed in
	 * (the one-line form `WET_CONFIG` takes). A consumer that remembers where a
	 * value came from needs it: a line number is only half an address once a
	 * file can include another */
	const char *file;
};

/* What the consumer does with an entry. `err` is the message; the engine puts
 * the line in front of it, so a callback says "unknown key 'x'" and the file
 * says "line 3: unknown key 'x'". */
typedef bool (*conf_apply)(struct conf_entry *entry, void *data, char *err,
		size_t errlen);

/* The lines a lenient parse could not read, each with the line — and the
 * fragment, when the line is in one — in front. A parse that runs past the last
 * slot counts the rest in `dropped`: the first few are the ones a person is
 * going to fix. */
#define CONF_ERRORS 8
#define CONF_ERROR 256

struct conf_errors {
	char text[CONF_ERRORS][CONF_ERROR];
	int count;
	int dropped;
};

/* Adds one message to `errors`; a no-op when it is NULL. */
void conf_errors_note(struct conf_errors *errors, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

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
 * state, so a fragment's keys are the ones it includes, in order. A relative
 * path is resolved against the directory of the file the line is in — `include
 * output.conf` means the file next to the one that says it, however deep the
 * chain is. A missing include is an error of the line that named it, and a file
 * that ends up including itself is an error of the include that closes the
 * circle rather than a depth that runs out. */
bool conf_parse_file(const char *path, conf_apply apply, void *data, char *err,
		size_t errlen);

/* As conf_parse_file(), but a line that does not read is a message in `errors`
 * and the parse goes on with the next one: the file is still the file, and a
 * typo costs one key its default instead of all of them. A missing or circular
 * include is one of those lines too — the fragment is skipped, the rest of the
 * file is read. Answers false only when the named file cannot be opened at all;
 * a line that is merely wrong is a message and not a refusal. */
bool conf_parse_file_lenient(const char *path, conf_apply apply, void *data,
		struct conf_errors *errors);

/* The same for text a caller has (`$WET_CONFIG`'s one-liner): a bad entry is a
 * message and the next entry is still read. */
bool conf_parse_text_lenient(const char *text, bool semicolons,
		conf_apply apply, void *data, struct conf_errors *errors);

#endif // WET_CONF_H
