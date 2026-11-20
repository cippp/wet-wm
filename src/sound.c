#define _POSIX_C_SOURCE 200809L

#include "wm.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-server-core.h>

/* Sound, as a notification asks for it: `sound-file` is a path to play once and
 * `sound-name` is a name from the freedesktop sound theme. The compositor is not
 * an audio client and does not become one: it starts the player that is already
 * on the machine and forgets about it, which is what a notification daemon does
 * and the reason this file has no library in it.
 *
 * Three things it is careful about. The name comes from an untrusted client, so
 * it is an argv and never a shell string (`execl`, not `sh -c`). A player that
 * cannot be found is a log line and not a failure — the plate is drawn anyway,
 * and the compositor starts. And the players it started are the only children
 * it waits for, so a session is not left with zombies behind every beep.
 */

/* How many players may be playing at once before the oldest is left to the
 * system: a notification storm is not a reason to hold a list without a bound */
#define SOUND_PLAYING 4

/* The players this compositor knows how to talk to, best first: canberra speaks
 * the sound theme's own names (`-i`) and files (`-f`), the others take a file.
 * The first one that is installed is used; a config line names another */
static const char *players[] = {
	"canberra-gtk-play",
	"pw-play",
	"paplay",
	"aplay",
};

static bool find_in_path(const char *name, char *out, size_t len) {
	if (name[0] == '/') {
		if (access(name, X_OK) == 0) {
			snprintf(out, len, "%s", name);
			return true;
		}
		return false;
	}
	const char *path = getenv("PATH");
	if (path == NULL) {
		path = "/usr/local/bin:/usr/bin:/bin";
	}
	const char *begin = path;
	while (*begin != '\0') {
		const char *end = strchr(begin, ':');
		size_t length = end != NULL ? (size_t)(end - begin) : strlen(begin);
		if (length > 0 && length < PATH_MAX) {
			char candidate[PATH_MAX];
			snprintf(candidate, sizeof(candidate), "%.*s/%s", (int)length,
				begin, name);
			if (access(candidate, X_OK) == 0) {
				snprintf(out, len, "%s", candidate);
				return true;
			}
		}
		if (end == NULL) {
			break;
		}
		begin = end + 1;
	}
	return false;
}

/* The program to run: the config's line, or the first player that is there */
static bool player_program(struct wm *wm, char *out, size_t len) {
	if (wm->config.notify_sound_command[0] != '\0') {
		return find_in_path(wm->config.notify_sound_command, out, len);
	}
	for (size_t i = 0; i < sizeof(players) / sizeof(players[0]); i++) {
		if (find_in_path(players[i], out, len)) {
			return true;
		}
	}
	return false;
}

/* `sound-name` to a file: the sound theme the specification names, in the data
 * directories. `freedesktop` is the theme every machine has a copy of, and a
 * name is looked for where the theme keeps its files */
static bool sound_file(const char *name, char *out, size_t len) {
	const char *home = getenv("HOME");
	const char *data_home = getenv("XDG_DATA_HOME");
	const char *data_dirs = getenv("XDG_DATA_DIRS");
	char roots[8 * PATH_MAX];
	snprintf(roots, sizeof(roots), "%s:%s/.local/share:%s",
		data_home != NULL ? data_home : "",
		home != NULL ? home : "",
		data_dirs != NULL ? data_dirs : "/usr/local/share:/usr/share");

	static const char *extensions[] = { "oga", "ogg", "wav" };
	const char *begin = roots;
	while (*begin != '\0') {
		const char *end = strchr(begin, ':');
		size_t length = end != NULL ? (size_t)(end - begin) : strlen(begin);
		if (length > 0 && length < PATH_MAX) {
			for (size_t e = 0; e < sizeof(extensions) / sizeof(extensions[0]);
					e++) {
				char candidate[PATH_MAX];
				snprintf(candidate, sizeof(candidate),
					"%.*s/sounds/freedesktop/stereo/%s.%s", (int)length,
					begin, name, extensions[e]);
				if (access(candidate, R_OK) == 0) {
					snprintf(out, len, "%s", candidate);
					return true;
				}
			}
		}
		if (end == NULL) {
			break;
		}
		begin = end + 1;
	}
	return false;
}

/* A player finished: the pids this compositor started are the only ones it
 * reaps, so whatever else forks here (`spawn`) is left exactly as it was */
static int sound_sigchld(int signal, void *data) {
	struct wm *wm = data;
	(void)signal;
	for (size_t i = 0; i < SOUND_PLAYING; i++) {
		if (wm->sound.pid[i] <= 0) {
			continue;
		}
		pid_t waited = waitpid(wm->sound.pid[i], NULL, WNOHANG);
		if (waited == wm->sound.pid[i] || (waited < 0 && errno != EINTR)) {
			wm->sound.pid[i] = 0;
		}
	}
	return 0;
}

bool sound_init(struct wm *wm) {
	wm->sound.pid[0] = 0;
	wm->sound.pid[1] = 0;
	wm->sound.pid[2] = 0;
	wm->sound.pid[3] = 0;
	// One signal source for every player, and the loop reads it: a fork in a
	// signal handler is not a thing to do, but reaping in one is fine
	wm->sound.sigchld = wl_event_loop_add_signal(
		wl_display_get_event_loop(wm->display), SIGCHLD, sound_sigchld, wm);
	return true;
}

void sound_fini(struct wm *wm) {
	if (wm->sound.sigchld != NULL) {
		wl_event_source_remove(wm->sound.sigchld);
		wm->sound.sigchld = NULL;
	}
}

void sound_play(struct wm *wm, const char *file, const char *name) {
	if (file == NULL && name == NULL) {
		return;
	}
	char program[PATH_MAX];
	if (!player_program(wm, program, sizeof(program))) {
		// Once: a session without a player is a session where every
		// notification would say the same thing
		if (!wm->sound.warned) {
			wm->sound.warned = true;
			wlr_log(WLR_INFO, "wet: no sound player on this machine: "
				"notifications are silent");
		}
		return;
	}

	// canberra speaks the theme's names and files; everything else takes a
	// file, so a name is resolved to one before the player is started
	bool canberra = strstr(program, "canberra") != NULL;
	const char *flag = NULL;
	char path[PATH_MAX];
	const char *argument = NULL;
	if (name != NULL) {
		if (canberra) {
			flag = "-i";
			argument = name;
		} else if (sound_file(name, path, sizeof(path))) {
			argument = path;
		}
	} else if (canberra) {
		flag = "-f";
		argument = file;
	} else {
		argument = file;
	}
	if (argument == NULL) {
		return;
	}

	size_t slot = 0;
	for (size_t i = 0; i < SOUND_PLAYING; i++) {
		if (wm->sound.pid[i] <= 0) {
			slot = i;
			break;
		}
	}

	pid_t pid = fork();
	if (pid < 0) {
		return;
	}
	if (pid == 0) {
		setsid();
		int devnull = open("/dev/null", O_WRONLY);
		if (devnull >= 0) {
			dup2(devnull, STDOUT_FILENO);
			dup2(devnull, STDERR_FILENO);
			close(devnull);
		}
		if (flag != NULL) {
			execl(program, program, flag, argument, (char *)NULL);
		} else {
			execl(program, program, argument, (char *)NULL);
		}
		_exit(127);
	}
	wm->sound.pid[slot] = pid;
}
