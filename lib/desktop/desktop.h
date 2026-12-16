/*
 * Desktop entries: a name a person types (`firefox`) to the `.desktop` file that
 * starts it and the picture its bar shows.
 *
 * A launcher is a list of names, and the names are the files the desktop already
 * installs: `<name>.desktop` under `applications/` in the XDG data directories,
 * read for its `Name`, `Exec` and `Icon`. Nothing here knows about the
 * compositor — no scene node, no `wlr_buffer` — so the rules are checked in
 * milliseconds and the bar only draws what this answers.
 *
 * What it deliberately does not do: localise (`Name[ro]` is read past; the entry's
 * own `Name` is the answer), or find an id whose file is in a subdirectory
 * (`kde4-konsole` names `kde4/konsole.desktop`). Both are a spec rule away, and
 * neither is what a bar with `firefox kitty gimp caja` in it asks for.
 */

#ifndef WET_DESKTOP_H
#define WET_DESKTOP_H

#include <limits.h>
#include <stdbool.h>
#include <stddef.h>

#define DESKTOP_ID_MAX 128
#define DESKTOP_NAME_MAX 128
#define DESKTOP_EXEC_MAX 512
#define DESKTOP_ICON_MAX 128
#define DESKTOP_GENERIC_MAX 128
#define DESKTOP_KEYWORDS_MAX 512
#define DESKTOP_MESSAGE_MAX 256

/* One entry, as the file says it. `exec` is the raw `Exec=` — the field codes
 * are `desktop_command()`'s business, because a launcher runs it and a bar
 * showing the name does not. `icon` is empty when the file names none;
 * `generic` is `GenericName=` (`Text Editor`, `Web Browser`) and empty when the
 * file names none — the line a launcher puts under the name, and the one a bar
 * has no room for; `keywords` is the raw `Keywords=` line (semicolon-separated
 * words a launcher searches, the standard place `pavucontrol` is written for
 * Volume Control); `terminal` is `Terminal=true`, which a launcher honours. */
struct desktop_entry {
	char id[DESKTOP_ID_MAX];
	char name[DESKTOP_NAME_MAX];
	char exec[DESKTOP_EXEC_MAX];
	char icon[DESKTOP_ICON_MAX];
	char generic[DESKTOP_GENERIC_MAX];
	char keywords[DESKTOP_KEYWORDS_MAX];
	char path[PATH_MAX];
	bool terminal;
	// `NoDisplay=true`: the file is installed and starts, and a list of
	// programs is not asked to show it. A bar that names it still gets it
	bool nodisplay;
};

/* The entry `id` names: `firefox` and `firefox.desktop` are the same name. The
 * search is `$XDG_DATA_HOME/applications`, then each
 * `$XDG_DATA_DIRS/applications`, then `/usr/share/applications` — the
 * specification's order, first file wins. False with `err` set when no file is
 * installed, when it has no `[Desktop Entry]` group, when it names no `Exec`, or
 * when it says `Hidden=true` (a deleted entry that is still on disk). */
bool desktop_find(const char *id, struct desktop_entry *out, char *err,
		size_t errlen);

/* How many entries a menu can hold. A desktop installs a few hundred; the
 * ceiling is what a fixed array takes and what the list is cut at */
#define DESKTOP_ENTRIES 512

/* Every entry the desktop installs, in the order a menu shows them: the
 * `applications/` directories walked in the specification's order, the first
 * file to name an id winning, and the entries sorted by `Name` with case
 * ignored. `Hidden=true` and `NoDisplay=true` are files that say they are not
 * listed — the first is a deleted entry still on disk, the second a program that
 * is a menu's business and not a launcher's — and a file that does not parse is
 * skipped rather than taking the list with it: a person who reads the menu wants
 * the programs, and the log line is `desktop_find()`'s answer to the same file.
 * Returns how many entries were written, at most `max`. */
int desktop_scan(struct desktop_entry *out, int max);

/* The command line for `entry`: its `Exec` with the field codes taken out
 * (`%f`, `%F`, `%u`, `%U` and the rest of the table, which a launched program is
 * asked for by a file manager it does not have) and `%%` turned back into `%`,
 * the spaces left by the work collapsed. False when nothing is left — an `Exec`
 * of `%f` is a command line with no program in it. */
bool desktop_command(const struct desktop_entry *entry, char *out,
		size_t outlen);

#endif // WET_DESKTOP_H
