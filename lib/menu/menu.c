#include "menu_score.h"

#include <stdbool.h>
#include <string.h>

/* ASCII only, on purpose: a name is compared byte for byte, so a UTF-8 name
 * matches a UTF-8 line exactly as it is written and never as a folded pair of
 * letters. The part of a desktop entry a person types is ASCII (`Firefox`,
 * `GIMP`, `Visual Studio Code`), and the rest is a match on the bytes they see.
 */
static int fold(int c) {
	return (c >= 'A' && c <= 'Z') ? c - 'A' + 'a' : c;
}

static bool is_word_start(char c) {
	return c == ' ' || c == '-' || c == '_' || c == '.' || c == '/'
		|| c == '(' || c == '[';
}

/* Does `typed` stand at `name + offset`, ignoring case? */
static bool matches_at(const char *name, size_t offset, const char *typed,
		size_t typed_len) {
	for (size_t i = 0; i < typed_len; i++) {
		if (fold(name[offset + i]) != fold(typed[i])) {
			return false;
		}
	}
	return true;
}

static bool starts_word(const char *name, size_t offset) {
	return offset == 0 || is_word_start(name[offset - 1]);
}

int menu_score(const char *typed, const char *name) {
	if (typed == NULL || name == NULL) {
		return 0;
	}
	size_t typed_len = strlen(typed);
	size_t name_len = strlen(name);
	if (typed_len == 0) {
		/* No filter: every name matches, and the list keeps its own order */
		return 1;
	}
	if (typed_len > name_len) {
		return 0;
	}

	/* The nearest match, unless a later one starts a word: `code` finds
	 * `Code` before `Visual Studio Code`, and both are substrings. The
	 * offsets are walked in order, so the first match is the nearest */
	size_t best = (size_t)-1;
	for (size_t offset = 0; offset + typed_len <= name_len; offset++) {
		if (!matches_at(name, offset, typed, typed_len)) {
			continue;
		}
		if (best == (size_t)-1) {
			best = offset;
		} else if (starts_word(name, offset) && !starts_word(name, best)) {
			best = offset;
		}
	}
	if (best == (size_t)-1) {
		return 0;
	}

	int score = 1000;
	if (best == 0) {
		score += 400;
	} else if (starts_word(name, best)) {
		score += 200;
	}
	/* The same spelling as what was typed is the same match, not a better
	 * one: the comparison above already ignores case, and this only says a
	 * person who typed the name's own case meant it */
	if (memcmp(name + best, typed, typed_len) == 0) {
		score += 50;
	}
	if (typed_len == name_len) {
		score += 300;
	}
	score -= (int)(best > 200 ? 200 : best);
	score -= (int)(name_len / 4 > 100 ? 100 : name_len / 4);

	return score > 0 ? score : 1;
}

int menu_score_fields(const char *typed, const char *name, const char *generic,
		const char *keywords, const char *id) {
	if (typed == NULL || *typed == '\0') {
		return 1;
	}
	int score = menu_score(typed, name);
	if (score > 1) {
		return score;
	}
	int best = 0;
	if (generic != NULL) {
		score = menu_score(typed, generic);
		if (score > best) {
			best = score;
		}
	}
	if (keywords != NULL) {
		const char *at = keywords;
		while (*at != '\0') {
			const char *end = strchr(at, ';');
			size_t len = end != NULL ? (size_t)(end - at) : strlen(at);
			if (len > 0 && len < 256) {
				char token[256];
				memcpy(token, at, len);
				token[len] = '\0';
				score = menu_score(typed, token);
				if (score > best) {
					best = score;
				}
			}
			if (end == NULL) {
				break;
			}
			at = end + 1;
		}
	}
	if (id != NULL) {
		score = menu_score(typed, id);
		if (score > best) {
			best = score;
		}
	}
	if (best <= 1) {
		return 0;
	}
	int secondary = best / 3;
	return secondary > 1 ? secondary : 2;
}
