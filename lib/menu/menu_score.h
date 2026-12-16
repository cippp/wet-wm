/*
 * The menu's score: how well a typed line names an entry.
 *
 * Nothing here knows about the compositor, the scene or the entries: it is a
 * comparison of two strings, and the menu (the plate with a field and a list)
 * is what will call it. That is the point of the split — an order that is wrong
 * is a bug in a function with a test, not in a frame nobody can read.
 *
 * The rule: the typed text has to be **in** the name, in one piece and without
 * regard to case. Letters skipped one at a time do not count — with them `f`
 * matches every name that has an f anywhere and the order of the list stops
 * saying anything. fuzzel's matcher (a thread pool, an incremental update, a
 * Levenshtein distance for typos) is machinery for tens of thousands of lines
 * from stdin; a menu of the desktop's entries is a few hundred names, so the
 * comparison happens on every keystroke and costs nothing.
 *
 * The score says which of several matches comes first:
 *
 *   +400  the match starts the name (`fire` for `Firefox`)
 *   +200  the match starts a word in the name (`code` for `Visual Studio Code`)
 *   +50   the match has the same case as what was typed (`FIRE` is still a
 *         match for `Firefox`; it is not a worse one)
 *   +300  the whole name is what was typed
 *   -pos  the number of characters before the match, so a match nearer the
 *         front wins when nothing else separates the two
 *   -len  the name's length, so `Firefox` beats `Firefox Developer Edition`
 *         for the same line — the shorter name is the one more likely meant
 *
 * 0 is no match. An empty line matches every name with 0's neighbour (1): no
 * filter at all, and the order is the list's own.
 */

#ifndef MENU_H
#define MENU_H

#include <stddef.h>

/* Higher is better; 0 is "the name does not have what was typed in it". */
int menu_score(const char *typed, const char *name);

/* An entry's score, with the name first and the fields a launcher also knows
 * second: `generic`, each `;`-separated word of `keywords`, and `id`. A name
 * match keeps the full menu_score so an entry named what was typed always ranks
 * above one that only mentions it in a keyword or its id; a match in one of the
 * other fields is worth a third of its menu_score, which is still enough to
 * find it and to order two such matches. 0 when none of the fields contains the
 * typed text. */
int menu_score_fields(const char *typed, const char *name, const char *generic,
		const char *keywords, const char *id);

#endif
