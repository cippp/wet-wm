/*
 * The bar's modules: one timer and one child per `module` line.
 *
 * The child is `/bin/sh -c <command>` with its stdout on a pipe and its stderr
 * on /dev/null, and the read is an fd source: nothing is waited for in the event
 * loop. The last non-empty line printed becomes the slot's text, handed to the
 * bar when it changes. A command still running at its next tick is killed — its
 * slot keeps what it last showed — so a module that hangs is a slot that stops
 * changing, not a bar that stops drawing.
 */
#include "modules.h"

#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdlib.h>
#include <string.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#include <wayland-server-core.h>

#include <wlr/util/log.h>

#include "infobar.h"
#include "wm.h"

/* The longest line a slot keeps, and the most of a command's output that is
 * held at all: a module is a line, and a command that prints a file is not one */
#define MODULE_TEXT_MAX 512
#define MODULE_OUTPUT_MAX 4096

struct module_run {
	struct wm *wm;
	int index;
	struct wl_event_source *timer;
	struct wl_event_source *reader;
	int fd;
	pid_t pid;
	/* What the slot shows, and everything read since the run started */
	char text[MODULE_TEXT_MAX];
	char output[MODULE_OUTPUT_MAX];
	size_t output_len;
};

struct modules {
	struct wm *wm;
	struct module_run run[INFOBAR_MODULES];
	struct wl_event_source *sigchld;
};

static void module_reader_stop(struct module_run *run) {
	if (run->reader != NULL) {
		wl_event_source_remove(run->reader);
		run->reader = NULL;
	}
	if (run->fd >= 0) {
		close(run->fd);
		run->fd = -1;
	}
}

/* Keep the tail of what a command prints: a command that writes more than the
 * buffer holds loses its beginning, not the line that is about to be drawn */
static void module_append(struct module_run *run, const char *data, size_t len) {
	size_t room = sizeof(run->output) - 1 - run->output_len;
	if (len > room) {
		size_t keep = sizeof(run->output) / 2;
		size_t drop = run->output_len > keep ? run->output_len - keep : 0;
		if (drop > 0) {
			memmove(run->output, run->output + drop,
				run->output_len - drop);
			run->output_len -= drop;
		}
		room = sizeof(run->output) - 1 - run->output_len;
		if (len > room) {
			data += len - room;
			len = room;
		}
	}
	memcpy(run->output + run->output_len, data, len);
	run->output_len += len;
	run->output[run->output_len] = '\0';
}

/* The last line of what the run printed, without its newline. A command that
 * ends its output in a newline printed that line, and an empty line at the end
 * is not the line to show */
static void module_take_text(struct module_run *run) {
	size_t end = run->output_len;
	while (end > 0 && (run->output[end - 1] == '\n'
			|| run->output[end - 1] == '\r')) {
		end--;
	}
	size_t start = end;
	while (start > 0 && run->output[start - 1] != '\n') {
		start--;
	}
	size_t length = end - start;
	if (length >= sizeof(run->text)) {
		length = sizeof(run->text) - 1;
	}
	char line[MODULE_TEXT_MAX];
	memcpy(line, run->output + start, length);
	line[length] = '\0';
	if (strcmp(line, run->text) == 0) {
		return;
	}
	memcpy(run->text, line, length + 1);
	infobar_module_text(run->wm, run->index, run->text);
}

static int module_read(int fd, uint32_t mask, void *data) {
	struct module_run *run = data;
	(void)mask;
	char chunk[512];
	for (;;) {
		ssize_t got = read(fd, chunk, sizeof(chunk));
		if (got > 0) {
			module_append(run, chunk, (size_t)got);
			continue;
		}
		if (got == 0) {
			break;
		}
		if (errno == EINTR) {
			continue;
		}
		if (errno == EAGAIN || errno == EWOULDBLOCK) {
			return 0;
		}
		break;
	}
	module_reader_stop(run);
	module_take_text(run);
	return 0;
}

/* Start the command: its own pipe, its own shell, and stderr where nobody
 * reads. The child clears the compositor's signal mask, as `spawn` does, so a
 * command run by a session that blocks signals is a command that can be
 * killed */
static void module_spawn(struct module_run *run) {
	const struct infobar_module *module =
		&run->wm->config.infobar_module.entry[run->index];
	int fds[2];
	if (pipe(fds) < 0) {
		wlr_log(WLR_ERROR, "wet: module %s: cannot make a pipe (%s)",
			module->name, strerror(errno));
		return;
	}
	pid_t pid = fork();
	if (pid < 0) {
		wlr_log(WLR_ERROR, "wet: module %s: cannot fork (%s)",
			module->name, strerror(errno));
		close(fds[0]);
		close(fds[1]);
		return;
	}
	if (pid == 0) {
		close(fds[0]);
		int null = open("/dev/null", O_WRONLY);
		if (null >= 0) {
			dup2(null, STDERR_FILENO);
			if (null > STDERR_FILENO) {
				close(null);
			}
		}
		if (dup2(fds[1], STDOUT_FILENO) < 0) {
			_exit(127);
		}
		if (fds[1] > STDOUT_FILENO) {
			close(fds[1]);
		}
		sigset_t signals;
		sigemptyset(&signals);
		sigprocmask(SIG_SETMASK, &signals, NULL);
		execl("/bin/sh", "/bin/sh", "-c", module->command, NULL);
		_exit(127);
	}
	close(fds[1]);
	int flags = fcntl(fds[0], F_GETFL, 0);
	if (flags >= 0) {
		fcntl(fds[0], F_SETFL, flags | O_NONBLOCK);
	}
	run->fd = fds[0];
	run->pid = pid;
	run->output_len = 0;
	run->output[0] = '\0';
	run->reader = wl_event_loop_add_fd(
		wl_display_get_event_loop(run->wm->display), fds[0],
		WL_EVENT_READABLE, module_read, run);
	if (run->reader == NULL) {
		module_reader_stop(run);
	}
}

static int module_tick(void *data) {
	struct module_run *run = data;
	const struct infobar_module *module =
		&run->wm->config.infobar_module.entry[run->index];
	module_reader_stop(run);
	if (run->pid > 0) {
		kill(run->pid, SIGKILL);
		pid_t waited = waitpid(run->pid, NULL, WNOHANG);
		if (waited != run->pid && !(waited < 0 && errno == ECHILD)) {
			/* Not reaped yet: the slot keeps what it showed and the
			 * SIGCHLD source reaps it; the next tick starts again */
			wl_event_source_timer_update(run->timer, module->interval);
			return 0;
		}
		run->pid = 0;
	}
	module_spawn(run);
	wl_event_source_timer_update(run->timer, module->interval);
	return 0;
}

/* Only the pids this file started are waited for: `spawn` and the sounds' own
 * players are not this module's children to reap */
static int modules_sigchld(int signal, void *data) {
	struct modules *modules = data;
	(void)signal;
	for (int i = 0; i < INFOBAR_MODULES; i++) {
		struct module_run *run = &modules->run[i];
		if (run->pid <= 0) {
			continue;
		}
		pid_t waited = waitpid(run->pid, NULL, WNOHANG);
		if (waited == run->pid || (waited < 0 && errno != EINTR)) {
			run->pid = 0;
		}
	}
	return 0;
}

void modules_start(struct wm *wm) {
	modules_finish(wm);
	int count = wm->config.infobar_module.count;
	if (count == 0) {
		return;
	}
	// A module is a line of text, and only the infobar has the room for one:
	// the launchbar is icons. No bar is no slots to fill either
	if (!wm->config.infobar_shown) {
		return;
	}
	struct modules *modules = calloc(1, sizeof(*modules));
	if (modules == NULL) {
		return;
	}
	modules->wm = wm;
	wm->modules = modules;
	// Every slot starts with no pipe. calloc's 0 is stdin, and `modules_finish`
	// closes whatever is not -1: a slot past the config's count would close the
	// compositor's fd 0, which a `reload` can be talking on — and the pipe of
	// the next run takes the number, so the reload's own connection would read
	// the module's output instead of answering on it
	for (int i = 0; i < INFOBAR_MODULES; i++) {
		modules->run[i].fd = -1;
	}
	for (int i = 0; i < count; i++) {
		struct module_run *run = &modules->run[i];
		run->wm = wm;
		run->index = i;
		run->fd = -1;
		run->timer = wl_event_loop_add_timer(
			wl_display_get_event_loop(wm->display), module_tick, run);
		if (run->timer == NULL) {
			continue;
		}
		// The first line is asked for now: a bar that waits for the first
		// interval is a bar with empty slots on it
		module_tick(run);
	}
	modules->sigchld = wl_event_loop_add_signal(
		wl_display_get_event_loop(wm->display), SIGCHLD,
		modules_sigchld, modules);
}

void modules_finish(struct wm *wm) {
	struct modules *modules = wm->modules;
	if (modules == NULL) {
		return;
	}
	// Every slot, not the config's count: a reload can name fewer modules
	// than the run before it, and the ones off the end still have a clock
	for (int i = 0; i < INFOBAR_MODULES; i++) {
		struct module_run *run = &modules->run[i];
		if (run->timer != NULL) {
			wl_event_source_remove(run->timer);
			run->timer = NULL;
		}
		module_reader_stop(run);
		if (run->pid > 0) {
			// A reload is a person's action, and a killed child is gone
			// at once: waiting here is what keeps it from being a zombie
			kill(run->pid, SIGKILL);
			waitpid(run->pid, NULL, 0);
			run->pid = 0;
		}
	}
	if (modules->sigchld != NULL) {
		wl_event_source_remove(modules->sigchld);
	}
	free(modules);
	wm->modules = NULL;
}

const char *modules_text(struct wm *wm, int index) {
	if (wm->modules == NULL || index < 0
			|| index >= wm->config.infobar_module.count) {
		return "";
	}
	return wm->modules->run[index].text;
}
