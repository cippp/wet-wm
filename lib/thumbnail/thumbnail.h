/*
 * A picture of a scene node at a scale the caller chooses.
 *
 * The capture protocol (`src/protocols/capture.c`) gives a recorder a live
 * source per window, at `capture_scale`. That is a stream a program owns. This
 * is the compositor's own one-shot picture: a node rendered once at a scale
 * and handed back as a buffer the scene can draw. The infobar's minimized cell
 * is the first consumer; a workspace overview or an alt-tab list would be the
 * next, calling it again whenever their picture is stale.
 *
 * The render is the same one the capture source does: a virtual output whose
 * mode is the node's extents times `scale`, with the scene rendered at that
 * box. The buffer comes back premultiplied ARGB8888, in the order the scene's
 * buffers use, with the background the scene clears to (black).
 */

#ifndef WET_THUMBNAIL_H
#define WET_THUMBNAIL_H

#include <stdbool.h>

struct wl_event_loop;
struct wlr_allocator;
struct wlr_buffer;
struct wlr_renderer;
struct wlr_scene_node;

/* Render `node` at `scale` times its own size into a buffer of its own.
 * A scale that is not positive or not finite is 1.0. Returns NULL when the
 * node has no extents or the render fails. The caller owns the buffer and
 * drops it with wlr_buffer_drop(). */
struct wlr_buffer *thumbnail_capture(struct wlr_scene_node *node,
	struct wlr_renderer *renderer, struct wlr_allocator *allocator,
	struct wl_event_loop *event_loop, double scale);

#endif
