/*
 * The card: a window's content in a tree of its own, placed and sized by the
 * compositor. What an overview is made of, and nothing else uses it.
 */
#include "wm.h"



void card_track_outputs(struct wl_listener *listener, void *data) {
	struct card_track *track = wl_container_of(listener, track, outputs_update);
	struct wlr_scene_outputs_update_event *event = data;

	track->updates += 1;
	track->outputs = (int)event->size;
	track->names[0] = '\0';
	for (size_t i = 0; i < event->size; i++) {
		size_t left = sizeof(track->names) - strlen(track->names) - 1;
		if (i > 0 && left > 0) {
			strncat(track->names, ",", left);
			left -= 1;
		}
		strncat(track->names, event->active[i]->output->name, left);
	}
}



void card_track_destroy(struct wl_listener *listener, void *data) {
	struct card_track *track = wl_container_of(listener, track, destroy);

	wl_list_remove(&track->outputs_update.link);
	wl_list_remove(&track->destroy.link);
	track->buffer = NULL;
}



void card_track_buffer(struct card_track *track,
		struct wlr_scene_buffer *buffer) {
	if (track->buffer == buffer) {
		return;
	}
	if (track->buffer != NULL) {
		wl_list_remove(&track->outputs_update.link);
		wl_list_remove(&track->destroy.link);
	}

	*track = (struct card_track){
		.buffer = buffer,
		.outputs_update = { .notify = card_track_outputs },
		.destroy = { .notify = card_track_destroy },
	};
	wl_signal_add(&buffer->events.outputs_update, &track->outputs_update);
	wl_signal_add(&buffer->node.events.destroy, &track->destroy);

	// The scene reports the membership when it changes, and the first report
	// happened when the node was created, before anything could listen. One
	// off/on cycle makes it report where the buffer stands now; the counters
	// start from there, so they count the changes the scenario makes.
	if (buffer->node.enabled) {
		wlr_scene_node_set_enabled(&buffer->node, false);
		wlr_scene_node_set_enabled(&buffer->node, true);
	}
	track->updates = 0;
}



/* One part per buffer the scene draws: the window's surface, its subsurfaces,
 * and anything else a client put in the window's tree. The buffer is the one
 * already in the scene, locked again by the new node, so the card holds the
 * pixels it was built from even if the client commits a new buffer over them. */
void add_card_part(struct wlr_scene_buffer *source, int sx, int sy,
		void *data) {
	struct card_build *build = data;
	if (source->buffer == NULL) {
		return;
	}

	int width = source->dst_width > 0 ? source->dst_width : source->buffer->width;
	int height = source->dst_height > 0 ? source->dst_height : source->buffer->height;
	struct wlr_scene_buffer *part = wlr_scene_buffer_create(build->tree,
		source->buffer);
	if (part == NULL) {
		return;
	}

	// Everything that decides what the node's pixels look like, so a card is the
	// window's picture and not an approximation of it: a scaled surface with a
	// viewport needs its source box, and a client can rotate a buffer
	wlr_scene_buffer_set_source_box(part, &source->src_box);
	wlr_scene_buffer_set_transform(part, source->transform);
	wlr_scene_buffer_set_filter_mode(part, source->filter_mode);
	wlr_scene_buffer_set_opacity(part, source->opacity);
	struct fx_corner_radii corners = source->corners;
	if (build->width != build->window_width) {
		corners.top_left = (int)(corners.top_left
			* (double)build->width / build->window_width + 0.5);
		corners.top_right = (int)(corners.top_right
			* (double)build->width / build->window_width + 0.5);
		corners.bottom_left = (int)(corners.bottom_left
			* (double)build->width / build->window_width + 0.5);
		corners.bottom_right = (int)(corners.bottom_right
			* (double)build->width / build->window_width + 0.5);
	}
	wlr_scene_buffer_set_corner_radii(part, corners);

	wlr_scene_buffer_set_dest_size(part,
		scale_round(width, build->window_width, build->width),
		scale_round(height, build->window_height, build->height));
	wlr_scene_node_set_position(&part->node,
		scale_round(sx, build->window_width, build->width),
		scale_round(sy, build->window_height, build->height));

	if (build->wm->card_track.buffer == NULL) {
		// The first part of a card stands for the card in `card_outputs`: every
		// part of a window is drawn over the same box, so they enter and leave
		// an output together
		card_track_buffer(&build->wm->card_track, part);
	}

	build->empty = false;
}



/* A card is up or it is not; both commands go through here, so the window is
 * never left disabled with nothing standing for it. */
void card_clear(struct wm *wm) {
	if (wm->card != NULL) {
		wlr_scene_node_destroy(&wm->card->node);
		wm->card = NULL;
	}
	struct client *client = find_client(wm, wm->card_client);
	if (client != NULL) {
		wlr_scene_node_set_enabled(&client->group->node, true);
	}
	wm->card_client = 0;
}



/* Builds the card's tree from the buffers the window draws right now, at the
 * rect the compositor last asked for. Called again on every commit of a carded
 * window, which is what keeps a card live. The walk the scene offers skips
 * disabled nodes and a carded window *is* disabled, so it is switched on for the
 * walk and off again before the frame is drawn: the only damage that costs is
 * the window's own box, which the commit that brought us here damages anyway. */
bool card_build(struct wm *wm, struct client *client) {
	if (wm->card != NULL) {
		wlr_scene_node_destroy(&wm->card->node);
		wm->card = NULL;
	}

	// The window's own extent is what the card's rect scales from: `--size` on
	// the client, not the buffer, which a scaled surface makes larger
	struct wlr_surface *surface = client->toplevel->base->surface;
	int window_width = surface->current.width;
	int window_height = surface->current.height;
	if (window_width <= 0 || window_height <= 0) {
		return false;
	}

	struct card_build build = {
		.wm = wm,
		.window_width = window_width,
		.window_height = window_height,
		.width = wm->card_width,
		.height = wm->card_height,
		.empty = true,
	};
	build.tree = wlr_scene_tree_create(&wm->scene->tree);
	if (build.tree == NULL) {
		return false;
	}
	wlr_scene_node_set_position(&build.tree->node, wm->card_x, wm->card_y);
	if (wm->card_clip_set) {
		pixman_region32_t clip;
		pixman_region32_init_rect(&clip, wm->card_clip.x, wm->card_clip.y,
			wm->card_clip.width, wm->card_clip.height);
		wlr_scene_node_set_clip_region(&build.tree->node, &clip);
		pixman_region32_fini(&clip);
	}

	bool enabled = client->group->node.enabled;
	if (!enabled) {
		wlr_scene_node_set_enabled(&client->group->node, true);
	}
	wlr_scene_node_for_each_buffer(&client->scene_tree->node, add_card_part,
		&build);
	if (!enabled) {
		wlr_scene_node_set_enabled(&client->group->node, false);
	}

	if (build.empty) {
		wlr_scene_node_destroy(&build.tree->node);
		return false;
	}
	wm->card = build.tree;
	return true;
}
