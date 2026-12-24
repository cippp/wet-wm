/*
 * `--ls`: the session's state, read back from the file and printed as a tree.
 *
 * `$XDG_RUNTIME_DIR/wet/state` is flat on purpose: every line says what it is, so
 * `grep` and `awk` read it without a parser. What a flat file cannot say is
 * *where*: a window's line names its workspace and its output, but the nine
 * workspaces are nine lines whichever screen is showing them, and the windows of
 * two monitors are interleaved in one list. This is the same file the way a
 * person looks at a session — one screen at a time, the workspace that is on it,
 * and the windows that screen is drawing — so a session can be inspected without
 * `lswt` and without a protocol that has no word for either an output or a
 * workspace.
 *
 * It is a formatter and not a second source of truth: it reads the file, writes
 * nothing, and does not reach the compositor. A state file left behind by a
 * session that ended is listed as it is; the caller can see the age of the file
 * if it matters.
 */

#include "wm.h"

/* One line of the state file, as the file says it: `--ls` rearranges the lines
 * and does not re-derive what they say, so a field added to the state is a field
 * this file carries without being taught about it */
struct output_record {
	char name[64];
	int width;
	int height;
	int x;
	int y;
	bool enabled;
};

struct workspace_record {
	int number;
	/* `workspace 1 main tile`: the line without its numbers, which is the whole
	 * of what a header says apart from the count */
	char head[160];
	int windows;
};

struct client_record {
	int id;
	int workspace;
	char output[64];
	const char *floating;
	const char *focus;
	char state[16];
	/* The box the surface has and the size it asked for at map: a file from a
	 * session of an older build has neither, which is what `has_box` says */
	bool has_box;
	int x, y, width, height;
	int wanted_width, wanted_height;
	// One token in the line: an app_id is the program's own string, so the
	// buffer is not the token's width guess — 200 characters is one app a
	// person can install. A longer one is refused below rather than
	// silently cut and read as the rest of the line
	char app_id[512];
	const char *title;
};

/* An array that grows by doubling: a session's state is a few dozen windows, and
 * a limit that a big session hits is a limit nobody remembers to raise */
static void *grow(void *array, size_t *count, size_t *capacity, size_t size) {
	if (*count < *capacity) {
		return array;
	}
	size_t wanted = *capacity > 0 ? *capacity * 2 : 8;
	void *grown = realloc(array, wanted * size);
	if (grown == NULL) {
		return NULL;
	}
	*capacity = wanted;
	return grown;
}

static char *read_file(const char *path, size_t *length) {
	FILE *file = fopen(path, "r");
	if (file == NULL) {
		return NULL;
	}
	size_t capacity = 4096;
	size_t used = 0;
	char *data = malloc(capacity);
	while (data != NULL && !feof(file)) {
		if (used + 1 >= capacity) {
			capacity *= 2;
			char *grown = realloc(data, capacity);
			if (grown == NULL) {
				free(data);
				data = NULL;
				break;
			}
			data = grown;
		}
		size_t got = fread(data + used, 1, capacity - used - 1, file);
		if (got == 0 && ferror(file)) {
			free(data);
			data = NULL;
			break;
		}
		used += got;
	}
	if (data != NULL) {
		data[used] = '\0';
	}
	*length = used;
	fclose(file);
	return data;
}

static bool parse_output(const char *line, struct output_record *output) {
	char name[64];
	char status[16];

	if (sscanf(line, "output %63s %dx%d at %d,%d %15s", name, &output->width,
			&output->height, &output->x, &output->y, status) != 6) {
		return false;
	}
	snprintf(output->name, sizeof(output->name), "%s", name);
	output->enabled = strcmp(status, "enabled") == 0;
	return true;
}

/* The header is the line up to `mfact` and the count it already carries is the
 * total for the workspace, not for this screen: the line is printed with that
 * number, so a workspace whose windows are split across two monitors does not
 * claim six of them under each */
static bool parse_workspace(const char *line, struct workspace_record *workspace) {
	const char *mfact = strstr(line, " mfact ");
	const char *windows = NULL;

	if (sscanf(line, "workspace %d", &workspace->number) != 1) {
		return false;
	}
	// Last one: a workspace can be named `windows`
	for (const char *found = strstr(line, " windows "); found != NULL;
			found = strstr(found + 1, " windows ")) {
		windows = found;
	}
	if (windows == NULL || sscanf(windows, " windows %d", &workspace->windows) != 1) {
		return false;
	}
	size_t length = mfact != NULL ? (size_t)(mfact - line) : strlen(line);
	if (length >= sizeof(workspace->head)) {
		length = sizeof(workspace->head) - 1;
	}
	memcpy(workspace->head, line, length);
	workspace->head[length] = '\0';
	return true;
}

static bool parse_client(const char *line, struct client_record *client) {
	char floating[8];
	char focus[16];
	int app_end = 0;
	int offset = 0;

	client->has_box = false;
	int fields = sscanf(line, "client %d workspace %d output %63s %7s %15s %15s"
		" geom %d,%d %dx%d wanted %dx%d app_id %511s%n",
		&client->id, &client->workspace, client->output, floating, focus,
		client->state, &client->x, &client->y, &client->width,
		&client->height, &client->wanted_width, &client->wanted_height,
		client->app_id, &app_end);
	if (fields == 13 && app_end > 0) {
		// The optional flags (`sticky`, `spawned`) come before the title,
		// which is the rest of the line; a file from before the flag moved
		// there had `sticky` after the title, and that remains part of the
		// title it prints
		const char *rest = line + app_end;
		while (strncmp(rest, " sticky", 7) == 0 && rest[7] == ' ') {
			rest += 7;
		}
		while (strncmp(rest, " spawned", 8) == 0 && rest[8] == ' ') {
			rest += 8;
		}
		if (strncmp(rest, " title ", 7) != 0) {
			return false;
		}
		client->title = rest + 7;
		client->has_box = true;
	} else {
		// A state file a session of an older build wrote: it has no box, and
		// the tree is still the tree its windows make
		fields = sscanf(line, "client %d workspace %d output %63s %7s %15s"
			" %15s app_id %511s title %n", &client->id,
			&client->workspace, client->output, floating, focus,
			client->state, client->app_id, &offset);
		if (fields != 7 || offset == 0) {
			return false;
		}
		client->title = line + offset;
	}
	client->floating = strcmp(floating, "float") == 0 ? "float" : "tile";
	client->focus = strcmp(focus, "focused") == 0 ? "focused" : "unfocused";
	return true;
}

/* The windows of one output on one workspace, in the order the file has them
 * (the layout's: the master column first) and aligned, so the columns read down.
 * `print` false counts them and prints nothing: the caller needs the count to
 * know whether the workspace gets a header at all */
static size_t clients_of(struct client_record *clients, size_t count,
		const char *output, int workspace, bool print) {
	size_t matched = 0;
	size_t width = 0;

	for (size_t i = 0; i < count; i++) {
		if (strcmp(clients[i].output, output) != 0
				|| clients[i].workspace != workspace) {
			continue;
		}
		matched++;
		size_t length = strlen(clients[i].app_id);
		if (length > width) {
			width = length;
		}
	}
	if (!print) {
		return matched;
	}
	for (size_t i = 0; i < count; i++) {
		if (strcmp(clients[i].output, output) != 0
				|| clients[i].workspace != workspace) {
			continue;
		}
		// The box the window has and the one it asked for, in the same two
		// columns for every window: a `-` where an older file said nothing
		char place[24], size[24], wanted[24];
		if (clients[i].has_box) {
			snprintf(place, sizeof(place), "%d,%d", clients[i].x,
				clients[i].y);
			snprintf(size, sizeof(size), "%dx%d", clients[i].width,
				clients[i].height);
			snprintf(wanted, sizeof(wanted), "%dx%d",
				clients[i].wanted_width, clients[i].wanted_height);
		} else {
			snprintf(place, sizeof(place), "-");
			snprintf(size, sizeof(size), "-");
			snprintf(wanted, sizeof(wanted), "-");
		}
		printf("    %2d  %-*s  %-5s %-9s %-10s  %-11s %-11s %-11s  %s\n",
			clients[i].id, (int)width, clients[i].app_id,
			clients[i].floating, clients[i].focus, clients[i].state,
			place, size, wanted, clients[i].title);
	}
	return matched;
}

int ls_main(void) {
	char path[PATH_MAX];
	char *text = NULL;
	struct output_record *outputs = NULL;
	size_t output_count = 0, output_capacity = 0;
	struct workspace_record *workspaces = NULL;
	size_t workspace_count = 0, workspace_capacity = 0;
	struct client_record *clients = NULL;
	size_t client_count = 0, client_capacity = 0;
	int current = 0;
	// The pid the session line names, and the write counter beside it: the
	// pid is a pid_t, but a negative one is not a session and is not warned about
	int session_pid = 0;
	unsigned long long session_seq = 0;
	int status = 1;

	if (!runtime_state_path(path, sizeof(path))) {
		fprintf(stderr, "wet: no $XDG_RUNTIME_DIR, so no state file to "
			"read\n");
		return 1;
	}
	size_t length = 0;
	text = read_file(path, &length);
	if (text == NULL) {
		fprintf(stderr, "wet: %s: %s\n", path, strerror(errno));
		if (errno == ENOENT) {
			fprintf(stderr, "wet: no session has written its state yet\n");
		}
		return 1;
	}

	for (char *line = text; line != NULL && *line != '\0'; ) {
		char *end = strchr(line, '\n');
		if (end != NULL) {
			*end = '\0';
		}
		if (sscanf(line, "wet session pid %d seq %llu", &session_pid,
				&session_seq) == 2) {
			// the header's second line: the session that wrote the file and
			// how many writes it has made
		} else if (sscanf(line, "current workspace %d", &current) == 1) {
			// the one line the tree needs a number from
		} else if (strncmp(line, "output ", 7) == 0) {
			struct output_record record;
			if (parse_output(line, &record)) {
				void *grown = grow(outputs, &output_count, &output_capacity,
					sizeof(*outputs));
				if (grown == NULL) {
					goto out;
				}
				outputs = grown;
				outputs[output_count++] = record;
			}
		} else if (strncmp(line, "workspace ", 10) == 0) {
			struct workspace_record record;
			if (parse_workspace(line, &record)) {
				void *grown = grow(workspaces, &workspace_count,
					&workspace_capacity, sizeof(*workspaces));
				if (grown == NULL) {
					goto out;
				}
				workspaces = grown;
				workspaces[workspace_count++] = record;
			}
		} else if (strncmp(line, "client ", 7) == 0) {
			struct client_record record;
			if (parse_client(line, &record)) {
				void *grown = grow(clients, &client_count, &client_capacity,
					sizeof(*clients));
				if (grown == NULL) {
					goto out;
				}
				clients = grown;
				clients[client_count++] = record;
			}
		}
		line = end != NULL ? end + 1 : NULL;
	}

	// A state file outlives the session that wrote it — the runtime directory is
	// removed by the session's own exit, but a session killed with a signal that
	// skips that leaves the file behind — and printing it silently would read as
	// a session still running. The pid is the test: it is either this process or
	// a live one, and a pid that does not exist is a session that ended
	if (session_pid > 0 && session_pid != (int)getpid()
			&& kill((pid_t)session_pid, 0) != 0 && errno == ESRCH) {
		fprintf(stderr, "wet: %s: the session that wrote this state (pid %d, "
			"seq %llu) is gone; this is what it left\n", path, session_pid,
			session_seq);
	}

	for (size_t i = 0; i < output_count; i++) {
		printf("%s %dx%d at %d,%d %s\n", outputs[i].name, outputs[i].width,
			outputs[i].height, outputs[i].x, outputs[i].y,
			outputs[i].enabled ? "enabled" : "disabled");
		// A screen that is off is drawing nothing: what it would draw is
		// what turning it back on brings, and a list of it here would be a
		// list of windows nobody can see
		if (!outputs[i].enabled) {
			continue;
		}
		for (size_t w = 0; w < workspace_count; w++) {
			int number = workspaces[w].number;
			bool here = number == current;
			size_t matching = clients_of(clients, client_count,
				outputs[i].name, number, false);
			// The workspace on screen is worth a header even with nothing
			// on it: which one that is, is the first thing being asked
			if (matching == 0 && !here) {
				continue;
			}
			// A mark column, so the three shapes stay three shapes: a screen
			// flush left, a workspace at two spaces, a window at four. The
			// count is the windows under it, and a workspace whose windows
			// are split across screens says the whole of it too — otherwise
			// "windows 3" over one line is a count that does not count
			printf("  %s %s  windows %zu", here ? "*" : "-",
				workspaces[w].head, matching);
			if (matching != (size_t)workspaces[w].windows) {
				printf(" of %d", workspaces[w].windows);
			}
			printf("\n");
			clients_of(clients, client_count, outputs[i].name, number, true);
		}
	}

	// A window the layout does not put on any screen (dragged off, or a session
	// with its last output gone) is still a window: it gets a section of its own
	// instead of disappearing from a list that means to be complete
	bool orphans = false;
	for (size_t i = 0; i < client_count; i++) {
		if (strcmp(clients[i].output, "-") == 0) {
			orphans = true;
			break;
		}
	}
	if (orphans) {
		printf("no output\n");
		for (size_t w = 0; w < workspace_count; w++) {
			int number = workspaces[w].number;
			if (clients_of(clients, client_count, "-", number, false) == 0) {
				continue;
			}
			printf("  %s %s\n", number == current ? "*" : "-",
				workspaces[w].head);
			clients_of(clients, client_count, "-", number, true);
		}
	}

	status = 0;
out:
	free(text);
	free(outputs);
	free(workspaces);
	free(clients);
	if (status != 0) {
		fprintf(stderr, "wet: out of memory reading %s\n", path);
	}
	return status;
}
