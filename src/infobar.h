/*
 * The infobar: the second bar, a plate at the top or the bottom with the
 * workspace dots and the command modules.
 *
 * It is the launchbar's sibling and not part of it: the launcher is a list of
 * programs that comes and goes, and the infobar is the session's own state, on
 * at all times it is configured. They can stand at two edges — the launcher at
 * the bottom, the infobar at the top — and neither knows about the other.
 *
 * The dots are the session's workspaces (`workspaces = 4` is four of them), the
 * current one lit; a click selects one and a turn of the wheel over the plate
 * steps through them. A workspace with a
 * critical notification waiting wears the critical colour of the plate, and is
 * lit again when the workspace is shown. The modules are the
 * lines `infobar_module` names: a command, a clock and a slot, drawn here from
 * the text `src/modules.c` hands over — a slot with a fixed width is a box the
 * text changes inside of, so a clock does not move the dots.
 *
 * Between the dots and the slots sits the cell of a window that asked to be
 * activated while it was on another workspace: the same critical colour, one
 * line with its name, and a press on it brings that workspace with the window
 * focused. The window itself does not move.
 */
#pragma once

#include <stdbool.h>

struct wm;
struct output;
struct client;
struct wlr_box;

/* Build the bar from the config on every output: also the reload path, where
 * the old plate goes and the new one is drawn. Nothing for a file with no
 * `infobar` line. */
void infobar_start(struct wm *wm);

/* The nodes a new output draws. False when there is no infobar, or when the
 * output has no scene output to draw on yet. */
bool infobar_output_add(struct wm *wm, struct output *output);
void infobar_output_remove(struct output *output);

/* The output moved or changed its box: the plate and everything on it again */
void infobar_output_place(struct wm *wm, struct output *output);

/* Above the windows, like the launchbar */
void infobar_raise(struct wm *wm);

/* One frame of the slide: what the pointer says the bar should be doing, and how
 * far it has gone. True while it is still moving, which is what asks for the next
 * frame. A line with no strip is a bar that never moves and this answers false. */
bool infobar_update(struct wm *wm);

/* The px the bar takes off the area the windows get: its thickness with
 * `infobar_space = 1`, and 0 otherwise. A bar with a strip reserves nothing — it
 * comes and goes, and a tiling that moved on every pointer motion is not an
 * option. The plate itself still reaches the screen's edge; what moves is where
 * the tiling stops. */
int infobar_reserved(struct wm *wm);

/* A left press at layout coordinates: true when it was on a workspace dot, which
 * means the workspace is the one it named. A press on the current dot does
 * nothing — it is not the toggle `workspace_switch()` is for the keys. */
bool infobar_click(struct wm *wm, double x, double y);

/* A wheel turn with the pointer on the plate: true when it moved the workspace,
 * so the wheel is not also sent to the window under it. `delta` is the turn's
 * own sign; one notch is one workspace, and the ends wrap. */
bool infobar_scroll(struct wm *wm, double delta);

/* The workspace changed: the lit dot is the new one */
void infobar_workspaces(struct wm *wm);

/* The notification list's badge, on every screen: dim when nothing arrived since
 * it was opened, lit when something did, the critical colour when one of those
 * was. Called when a message goes into the list and when the list is opened */
void infobar_history(struct wm *wm);

/* The idle inhibitor's dot, on every screen: lit while the switch is on, dim
 * while it is not. Called when the switch moves, from the key and from the dot
 * itself, so a press on the dot is the same press as the binding */
void infobar_idle(struct wm *wm);

/* A window started or stopped asking for the screen from another workspace: the
 * cell between the dots and the slots says which one, and the press on it is
 * `workspace_switch()` plus a focus — the screen goes to the window. Its name is
 * cut to the cell's width, the way a fixed-width module slot cuts its line */
void infobar_urgent(struct wm *wm);

/* The windows the workspace has taken off the screen: one cell per minimized
 * window, its application's icon (the square the launcher draws when there is no
 * picture), and a press on one brings the window back in the box it had. The
 * cells are rebuilt from the client list, so a window that is restored or that
 * goes away takes its cell without anybody holding an index */
void infobar_taskbar(struct wm *wm);

/* The box of a minimized window's cell on its screen's bar: the target of the
 * minimize slide and the start of the restore one. False when it has no cell */
bool infobar_taskbar_cell(struct wm *wm, struct client *client,
		struct wlr_box *out);

/* One frame of the cells' pop: a window that just landed in its cell makes the
 * icon and the slot swell a little past their size and settle back. True while
 * one is still on its way, so the frame loop keeps drawing */
bool infobar_taskbar_update(struct wm *wm);

/*
 * The pointer moved: a cell of the row under it rests there for a moment and
 * then says the whole title of the window it stands for, in a plate of ours
 * above the bar. The cells carry the application's picture, and two windows of
 * one application carry the same one — the title is what tells them apart, and
 * a cut line on the cell would not (every tab of a browser starts alike). The
 * delay is `INFOBAR_TIP_MS`, and a pointer that leaves the cell before it runs
 * out never draws anything.
 */
void infobar_hover(struct wm *wm, double x, double y);

/* The title's popup goes away, now: a press, a rebuild of the row, and a bar
 * that slides out all mean the cell it hangs from is not where it was */
void infobar_tip_hide(struct wm *wm);

/* A module printed a line, or nothing: its slot is drawn again, and the plate
 * moves if the slot's width changed */
void infobar_module_text(struct wm *wm, int index, const char *text);

/* Whether the pointer is on the infobar's plate, at layout coordinates */
bool infobar_pointer_on(struct wm *wm, double x, double y);
