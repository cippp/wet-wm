/*
 * The desktop entry, without a compositor: a name to a file, the three keys a
 * launcher reads out of it, and its `Exec` to a command line.
 *
 * The data directories are a temporary tree, so the test says what it looks at:
 * `XDG_DATA_HOME` is the tree, and `XDG_DATA_DIRS` is a path with nothing on it,
 * so nothing installed on the machine can answer in place of the fixture.
 */

#include "desktop.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

static int failures;

#define CHECK(what, condition) do { \
	if (!(condition)) { \
		fprintf(stderr, "desktop: %s\n", what); \
		failures++; \
	} \
} while (0)

static char home[128];

/* `applications/<name>.desktop` in the fixture tree, with `text` in it. */
static const char *write_entry(const char *name, const char *text) {
	static char paths[8][PATH_MAX];
	static int index;
	char *path = paths[index++ % 8];
	snprintf(path, PATH_MAX, "%s/applications/%s.desktop", home, name);
	FILE *file = fopen(path, "w");
	if (file == NULL) {
		fprintf(stderr, "desktop: cannot write %s\n", path);
		exit(1);
	}
	fputs(text, file);
	fclose(file);
	return path;
}

static void test_find(void) {
	char err[DESKTOP_MESSAGE_MAX] = "";
	struct desktop_entry entry;

	write_entry("firefox",
		"[Desktop Entry]\n"
		"Type=Application\n"
		"Name=Firefox\n"
		"Exec=/usr/bin/firefox %u\n"
		"Icon=firefox\n"
		"GenericName=Web Browser\n"
		"Keywords=web;browser;pavucontrol;\n"
		"Keywords[ro]=navigator\n"
		"Terminal=false\n");
	if (!desktop_find("firefox", &entry, err, sizeof(err))) {
		fprintf(stderr, "desktop: firefox: %s\n", err);
		failures++;
	} else {
		CHECK("the name the file says", strcmp(entry.name, "Firefox") == 0);
		CHECK("the exec the file says",
				strcmp(entry.exec, "/usr/bin/firefox %u") == 0);
		CHECK("the icon the file says", strcmp(entry.icon, "firefox") == 0);
		CHECK("the generic name the file says",
				strcmp(entry.generic, "Web Browser") == 0);
		CHECK("the keywords the file says",
				strcmp(entry.keywords, "web;browser;pavucontrol;") == 0);
	}

	// The id and the file name are the same name, with or without the suffix
	if (!desktop_find("firefox.desktop", &entry, err, sizeof(err))) {
		fprintf(stderr, "desktop: firefox.desktop: %s\n", err);
		failures++;
	} else {
		CHECK("`firefox.desktop` is `firefox`",
				strcmp(entry.id, "firefox") == 0);
	}

	// The name is the entry's, not the directory's: a `Name[ro]` is another
	// language and a `[Desktop Action]` has its own `Exec`
	write_entry("gimp",
		"Name=Before the group\n"
		"[Desktop Entry]\n"
		"Name=GIMP\n"
		"Name[ro]=GIMP lucrător\n"
		"Exec=gimp-2.10 %U\n"
		"[Desktop Action new-window]\n"
		"Name=New window\n"
		"Exec=gimp-2.10 --new-instance\n");
	if (!desktop_find("gimp", &entry, err, sizeof(err))) {
		fprintf(stderr, "desktop: gimp: %s\n", err);
		failures++;
	} else {
		CHECK("the localised name is not the name",
				strcmp(entry.name, "GIMP") == 0);
		CHECK("the action's Exec is not the entry's",
				strcmp(entry.exec, "gimp-2.10 %U") == 0);
	}

	// A file with no Name is named by its id: the bar has to show something
	write_entry("kitty",
		"[Desktop Entry]\n"
		"Name[ro]=Kitty\n"
		"Exec=kitty\n"
		"Terminal=true\n");
	if (!desktop_find("kitty", &entry, err, sizeof(err))) {
		fprintf(stderr, "desktop: kitty: %s\n", err);
		failures++;
	} else {
		CHECK("no Name is the id", strcmp(entry.name, "kitty") == 0);
		CHECK("Terminal=true is read", entry.terminal);
		CHECK("an entry with no Icon has none", entry.icon[0] == '\0');
		CHECK("an entry with no GenericName has none",
				entry.generic[0] == '\0');
		CHECK("an entry with no Keywords has none",
				entry.keywords[0] == '\0');
	}
}

static void test_missing(void) {
	char err[DESKTOP_MESSAGE_MAX] = "";
	struct desktop_entry entry;

	struct {
		const char *name;
		const char *text;
		const char *what;
	} cases[] = {
		{ "hidden", "[Desktop Entry]\nHidden=true\nExec=x\n",
				"an entry that says it is not installed" },
		{ "noexec", "[Desktop Entry]\nName=No exec\n",
				"an entry with no Exec" },
		{ "nogroup", "Name=No group\nExec=x\n",
				"a file with no [Desktop Entry]" },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		write_entry(cases[i].name, cases[i].text);
		err[0] = '\0';
		if (desktop_find(cases[i].name, &entry, err, sizeof(err))) {
			fprintf(stderr, "desktop: %s was taken\n", cases[i].what);
			failures++;
		} else if (err[0] == '\0') {
			fprintf(stderr, "desktop: %s failed without a message\n",
					cases[i].what);
			failures++;
		}
	}

	err[0] = '\0';
	if (desktop_find("nosuchprogram", &entry, err, sizeof(err))) {
		fprintf(stderr, "desktop: a name with no file was taken\n");
		failures++;
	} else if (strstr(err, "nosuchprogram.desktop") == NULL) {
		fprintf(stderr, "desktop: the message does not name the file: %s\n",
				err);
		failures++;
	}
}

/* The second directory is the answer only when the first has nothing: a
 * `Hidden=true` in the user's tree is the user saying "not this one", and the
 * system's file is still there. */
static void test_order(void) {
	char err[DESKTOP_MESSAGE_MAX] = "";
	struct desktop_entry entry;
	write_entry("dupe", "[Desktop Entry]\nName=Hidden one\n"
			"Hidden=true\nExec=hidden\n");

	char system[128];
	snprintf(system, sizeof(system), "/tmp/wet-desktop-test-%d-system", (int)getpid());
	mkdir(system, 0755);
	char applications[192];
	snprintf(applications, sizeof(applications), "%s/applications", system);
	mkdir(applications, 0755);
	char path[PATH_MAX];
	snprintf(path, PATH_MAX, "%s/dupe.desktop", applications);
	FILE *file = fopen(path, "w");
	if (file == NULL) {
		fprintf(stderr, "desktop: cannot write %s\n", path);
		exit(1);
	}
	fputs("[Desktop Entry]\nName=System one\nExec=system\n", file);
	fclose(file);

	setenv("XDG_DATA_DIRS", system, 1);
	if (!desktop_find("dupe", &entry, err, sizeof(err))) {
		fprintf(stderr, "desktop: the second directory: %s\n", err);
		failures++;
	} else {
		CHECK("a hidden entry lets the next directory answer",
				strcmp(entry.name, "System one") == 0);
	}
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);
}

/* A menu's list: every entry, the ones that say they are not listed left out, a
 * broken file skipped, and the names in the order a person reads them — with the
 * first directory winning an id that is in two of them, as one lookup does. */
static void test_scan(void) {
	write_entry("zeta",
		"[Desktop Entry]\nName=zeta\nExec=zeta\n");
	write_entry("alpha",
		"[Desktop Entry]\nName=Alpha\nExec=alpha\n");
	write_entry("notlisted",
		"[Desktop Entry]\nName=Not Listed\nExec=nope\nNoDisplay=true\n");
	write_entry("broken", "no group and no exec\n");
	write_entry("dupe2",
		"[Desktop Entry]\nName=Mine Here\nExec=mine\n");

	char system[128];
	snprintf(system, sizeof(system), "/tmp/wet-desktop-test-%d-scan",
			(int)getpid());
	mkdir(system, 0755);
	char applications[192];
	snprintf(applications, sizeof(applications), "%s/applications", system);
	mkdir(applications, 0755);
	char path[PATH_MAX];
	snprintf(path, PATH_MAX, "%s/dupe2.desktop", applications);
	FILE *file = fopen(path, "w");
	if (file == NULL) {
		fprintf(stderr, "desktop: cannot write %s\n", path);
		exit(1);
	}
	fputs("[Desktop Entry]\nName=System Here\nExec=system-dupe\n"
			"NoDisplay=true\n", file);
	fclose(file);
	// Another file in the system directory, which the home tree does not have
	snprintf(path, PATH_MAX, "%s/systemdesc.desktop", applications);
	file = fopen(path, "w");
	if (file == NULL) {
		fprintf(stderr, "desktop: cannot write %s\n", path);
		exit(1);
	}
	fputs("[Desktop Entry]\nName=sysdesc\nExec=sysdesc\n", file);
	fclose(file);

	setenv("XDG_DATA_DIRS", system, 1);
	struct desktop_entry list[DESKTOP_ENTRIES];
	int count = desktop_scan(list, DESKTOP_ENTRIES);
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);

	bool has_alpha = false, has_zeta = false, has_sysdesc = false;
	bool has_notlisted = false, has_broken = false, has_mine = false;
	for (int i = 0; i < count; i++) {
		has_alpha |= strcmp(list[i].name, "Alpha") == 0;
		has_zeta |= strcmp(list[i].name, "zeta") == 0;
		has_sysdesc |= strcmp(list[i].name, "sysdesc") == 0;
		has_notlisted |= strcmp(list[i].name, "Not Listed") == 0;
		has_broken |= strcmp(list[i].name, "broken") == 0;
		has_mine |= strcmp(list[i].name, "Mine Here") == 0;
	}
	CHECK("the list has the entries", has_alpha && has_zeta);
	CHECK("and the ones from the other directory", has_sysdesc);
	CHECK("`NoDisplay=true` is not in a menu", !has_notlisted);
	CHECK("a file that does not parse is skipped, not the list",
			!has_broken && has_alpha);
	CHECK("the first directory wins a name", has_mine);
	CHECK("the names are sorted as a person reads them",
			count >= 2 && strcasecmp(list[0].name, "Alpha") == 0);

	// The ceiling is the caller's array, and it is not overrun
	struct desktop_entry few[1];
	setenv("XDG_DATA_DIRS", system, 1);
	CHECK("a list is cut at the room it was given",
			desktop_scan(few, 1) == 1);
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);
}

static void test_command(void) {
	struct desktop_entry entry = {0};
	struct {
		const char *exec;
		const char *want;
	} cases[] = {
		{ "/usr/bin/firefox %u", "/usr/bin/firefox" },
		{ "firefox %U", "firefox" },
		{ "gimp-2.10 --new-instance %f", "gimp-2.10 --new-instance" },
		{ "sh -c \"echo  hi\" %i", "sh -c \"echo hi\"" },
		{ "sh  -c   something", "sh -c something" },
		{ "printf 100%%", "printf 100%" },
		{ "kitty", "kitty" },
		{ "%f", "" },
	};
	for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); i++) {
		char out[DESKTOP_EXEC_MAX];
		snprintf(entry.exec, sizeof(entry.exec), "%s", cases[i].exec);
		bool ok = desktop_command(&entry, out, sizeof(out));
		if (cases[i].want[0] == '\0') {
			CHECK("a command line with no program is refused", !ok);
			continue;
		}
		if (!ok) {
			fprintf(stderr, "desktop: `%s` was refused\n", cases[i].exec);
			failures++;
			continue;
		}
		if (strcmp(out, cases[i].want) != 0) {
			fprintf(stderr, "desktop: `%s` gave `%s`, not `%s`\n",
					cases[i].exec, out, cases[i].want);
			failures++;
		}
	}
}

/* `$XDG_DATA_HOME` unset is `$HOME/.local/share`, and the entries a person
 * writes live there: a session that does not export the variable had its own
 * launchers invisible while the system's worked, which reads as "the bar does
 * not want my entry". */
static void test_home_default(void) {
	char err[DESKTOP_MESSAGE_MAX] = "";
	struct desktop_entry entry;
	char root[128];
	snprintf(root, sizeof(root), "/tmp/wet-desktop-home-%d", (int)getpid());
	mkdir(root, 0755);
	char local[192];
	snprintf(local, sizeof(local), "%s/.local", root);
	mkdir(local, 0755);
	char share[192];
	snprintf(share, sizeof(share), "%s/.local/share", root);
	mkdir(share, 0755);
	char applications[192];
	snprintf(applications, sizeof(applications), "%s/.local/share/applications",
			root);
	mkdir(applications, 0755);
	char path[PATH_MAX];
	snprintf(path, PATH_MAX, "%s/mine.desktop", applications);
	FILE *file = fopen(path, "w");
	if (file == NULL) {
		fprintf(stderr, "desktop: cannot write %s\n", path);
		exit(1);
	}
	fputs("[Desktop Entry]\nName=Mine\nExec=/usr/bin/mine\n", file);
	fclose(file);

	char previous[PATH_MAX] = "";
	const char *was = getenv("XDG_DATA_HOME");
	if (was != NULL) {
		snprintf(previous, sizeof(previous), "%s", was);
	}
	char previous_home[PATH_MAX] = "";
	const char *old_home = getenv("HOME");
	if (old_home != NULL) {
		snprintf(previous_home, sizeof(previous_home), "%s", old_home);
	}

	unsetenv("XDG_DATA_HOME");
	setenv("HOME", root, 1);
	if (!desktop_find("mine", &entry, err, sizeof(err))) {
		fprintf(stderr, "desktop: under $HOME/.local/share: %s\n", err);
		failures++;
	} else {
		CHECK("the name the file says, with no XDG_DATA_HOME",
				strcmp(entry.name, "Mine") == 0);
	}

	if (previous[0] != '\0') {
		setenv("XDG_DATA_HOME", previous, 1);
	}
	if (previous_home[0] != '\0') {
		setenv("HOME", previous_home, 1);
	}
}

int main(void) {
	snprintf(home, sizeof(home), "/tmp/wet-desktop-test-%d", (int)getpid());
	mkdir(home, 0755);
	char applications[192];
	snprintf(applications, sizeof(applications), "%s/applications", home);
	mkdir(applications, 0755);
	setenv("XDG_DATA_HOME", home, 1);
	setenv("XDG_DATA_DIRS", "/nonexistent", 1);

	test_find();
	test_missing();
	test_order();
	test_scan();
	test_command();
	test_home_default();

	if (failures != 0) {
		fprintf(stderr, "desktop: %d check(s) failed\n", failures);
		return 1;
	}
	printf("desktop: a name finds its file, the entry reads its three keys, and "
			"its Exec is a command line\n");
	return 0;
}
