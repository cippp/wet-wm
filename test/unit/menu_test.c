/*
 * The menu's score, without a compositor and without a name list: two strings,
 * a number, and the order the numbers put a list in.
 *
 * What it is for: the plate the menu will draw has a list in the order this
 * says, so an order that is wrong is caught here — where the reason is printed —
 * instead of in a frame nobody can read.
 */

#include "menu_score.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(what, condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "menu: %s\n", what); \
		failures++; \
	} \
} while (0)

/* Sorts names by score, best first, keeping the list's order for equal scores —
 * which is what the menu will do, and what makes the order of two entries with
 * the same words in them predictable. */
static void rank(const char *typed, const char *const *names, size_t count,
		size_t *out) {
	for (size_t i = 0; i < count; i++) {
		out[i] = i;
	}
	for (size_t i = 1; i < count; i++) {
		size_t j = i;
		while (j > 0 && menu_score(typed, names[out[j - 1]])
				< menu_score(typed, names[out[j]])) {
			size_t swap = out[j - 1];
			out[j - 1] = out[j];
			out[j] = swap;
			j--;
		}
	}
}

static void check_order(const char *typed, const char *const *names,
		size_t count, const char *const *expected, size_t expected_count) {
	size_t *order = calloc(count, sizeof(order[0]));
	rank(typed, names, count, order);
	size_t kept = 0;
	for (size_t i = 0; i < count; i++) {
		if (menu_score(typed, names[order[i]]) > 1) {
			kept++;
		}
	}
	if (kept != expected_count) {
		fprintf(stderr, "menu: `%s` matched %zu names, not %zu\n",
			typed, kept, expected_count);
		failures++;
		free(order);
		return;
	}
	size_t seen = 0;
	for (size_t i = 0; i < count; i++) {
		if (menu_score(typed, names[order[i]]) <= 1) {
			continue;
		}
		if (strcmp(names[order[i]], expected[seen]) != 0) {
			fprintf(stderr, "menu: `%s` put %s where %s should be\n",
				typed, names[order[i]], expected[seen]);
			failures++;
			break;
		}
		seen++;
	}
	free(order);
}

static void test_no_match(void) {
	CHECK("a name without the line in it", menu_score("ffx", "Firefox") == 0);
	CHECK("letters of the line, skipped",
		menu_score("fo", "fxo") == 0);
	CHECK("a line longer than the name",
		menu_score("firefoxes", "Firefox") == 0);
	CHECK("nothing", menu_score(NULL, "Firefox") == 0);
	CHECK("no name", menu_score("fire", NULL) == 0);
}

static void test_in_one_piece(void) {
	/* In the name, in one piece: `foo` IS in `barfoo` and has to match — the
	 * rule is about skipped letters, not about where the word starts */
	CHECK("a line inside the name", menu_score("foo", "barfoo") > 1);
	CHECK("a line at the front of the name", menu_score("foo", "foobar") > 1);
	CHECK("an empty line matches everything",
		menu_score("", "anything") > 0);
	/* ...and the piece that starts the name wins over the piece inside it */
	CHECK("the front of the name beats the middle",
		menu_score("foo", "foobar") > menu_score("foo", "barfoo"));
}

static void test_case(void) {
	CHECK("the name's own case", menu_score("Fire", "Firefox") > 1);
	CHECK("another case finds it too", menu_score("FIRE", "Firefox") > 1);
	CHECK("the same match either way, plus the spelling",
		menu_score("Fire", "Firefox") > menu_score("FIRE", "Firefox"));
}

static void test_whole_name(void) {
	CHECK("the name typed out", menu_score("firefox", "Firefox")
		> menu_score("fire", "Firefox"));
}

static void test_fields(void) {
	/* The launcher searches what the desktop entry says about the program,
	 * not only the Name it draws: `pavu` is in Volume Control's Keywords,
	 * Exec and id, and in none of its displayed name. */
	CHECK("a keyword finds the entry",
		menu_score_fields("pavu", "Volume Control", "Volume Control",
			"pavucontrol;PulseAudio;Volume", "mixer") > 1);
	CHECK("a keyword starts a word in the list",
		menu_score_fields("pulse", "Volume Control", "",
			"pavucontrol;PulseAudio", "mixer") > 1);
	CHECK("the id finds the entry",
		menu_score_fields("pulseaudio", "Volume Control", "", "",
			"org.pulseaudio.pavucontrol") > 1);
	CHECK("the generic name finds the entry",
		menu_score_fields("browser", "Firefox", "Web Browser", "",
			"firefox") > 1);
	CHECK("letters do not span two keywords",
		menu_score_fields("oob", "Other", "", "foo;bar", "other") == 0);
	CHECK("the name match is the full name score",
		menu_score_fields("fire", "Firefox", "Web Browser", "web",
			"firefox") == menu_score("fire", "Firefox"));
	CHECK("a name match outranks a keyword match",
		menu_score_fields("fire", "Firefox", "", "", "x")
			> menu_score_fields("fire", "Other", "", "firefox", "other"));
	CHECK("nothing in any field is no match",
		menu_score_fields("zzz", "Firefox", "Web Browser", "web;fast",
			"firefox") == 0);
}

int main(void) {
	test_no_match();
	test_fields();
	test_in_one_piece();
	test_case();
	test_whole_name();

	/* `fire`: both FireFox entries, the shorter one first */
	static const char *const browsers[] = {
		"Firefox Developer Edition",
		"Firefox",
		"Chromium",
	};
	static const char *const fire_order[] = { "Firefox",
		"Firefox Developer Edition" };
	check_order("fire", browsers, 3, fire_order, 2);

	/* `code`: a name that is the word beats a name that has it inside */
	static const char *const editors[] = {
		"Visual Studio Code",
		"Code",
		"Gedit",
	};
	static const char *const code_order[] = { "Code", "Visual Studio Code" };
	check_order("code", editors, 3, code_order, 2);

	/* A word in the middle is not a worse match than a word at the front if
	 * it starts with it: both start a word, so the nearer one wins */
	static const char *const words[] = {
		"Deck",
		"Grid",
		"Grid Deck",
	};
	static const char *const deck_order[] = { "Deck", "Grid Deck" };
	check_order("deck", words, 3, deck_order, 2);

	/* `code` in the same two names, one with a space: the word wins over the
	 * letters being nearer the front (`VSCode` has the match at 2, `VS Code`
	 * at 3 — without the word-start bonus the first one would be first) */
	static const char *const spellings[] = { "VSCode", "VS Code" };
	static const char *const spelling_order[] = { "VS Code", "VSCode" };
	check_order("code", spellings, 2, spelling_order, 2);

	/* Nothing matches, and the list keeps its own order */
	static const char *const nothing[] = { "Alpha", "Beta" };
	check_order("zzz", nothing, 2, NULL, 0);

	if (failures != 0) {
		fprintf(stderr, "menu: %d failure(s)\n", failures);
		return 1;
	}
	printf("menu: the score puts the match a person meant first\n");
	return 0;
}
