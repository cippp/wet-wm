/*
 * The weld seam: when a dragged floating window sticks to another window, a
 * hot front walks along the edge they share. It jumps from segment to segment
 * instead of moving evenly, leaves a cooling trail behind it, throws sparks off
 * the edge, and blooms briefly at the two corners of the seam.
 *
 * The nodes live in a tree of their own, above the windows and the panels, and
 * only while an animation is on: `snap_anim = off` (or a 0 duration) creates
 * none, and the tree is destroyed once `animations[snap] + weld_trail` has
 * passed. The position of the seam comes from the frame boxes of the two
 * windows, so it does not depend on a border being drawn. A warp model can
 * hold the drawn window behind its snapped logical box: the seam waits until
 * the drawn frame edge closes the gap, so the front starts when the two
 * windows visibly meet, not when the logical box snaps.
 */
#include "wm.h"

#include <math.h>

static float weld_noise(uint64_t x) {
	x ^= x >> 33;
	x *= 0xff51afd7ed558ccdULL;
	x ^= x >> 33;
	x *= 0xc4ceb9fe1a85ec53ULL;
	x ^= x >> 33;
	return (float)(x & 0xffff) / 65535.0f;
}

static void weld_colour(uint32_t colour, float alpha, float out[4]) {
	color_rgba(colour, out);
	for (int i = 0; i < 4; i++) {
		out[i] *= alpha;
	}
}

static struct wlr_scene_rect *weld_rect(struct wlr_scene_tree *tree) {
	const float clear[4] = {0};
	struct wlr_scene_rect *rect = wlr_scene_rect_create(tree, 0, 0, clear);
	if (rect != NULL) {
		wlr_scene_node_set_enabled(&rect->node, false);
	}
	return rect;
}

/* A rect starting at `along_start` and running `along_len` along the seam,
 * `across` wide across it. For a vertical seam `line` is x and the along axis
 * is y; for a horizontal seam it is the other way around. */
static void weld_place(struct wlr_scene_rect *rect, bool vertical, int line,
		int along_start, int along_len, int across, uint32_t colour,
		float alpha) {
	if (rect == NULL) {
		return;
	}
	if (alpha <= 0.004f || along_len < 1 || across < 1) {
		wlr_scene_node_set_enabled(&rect->node, false);
		return;
	}
	int x, y, width, height;
	if (vertical) {
		x = line - across / 2;
		y = along_start;
		width = across;
		height = along_len;
	} else {
		x = along_start;
		y = line - across / 2;
		width = along_len;
		height = across;
	}
	float rgba[4];
	weld_colour(colour, alpha, rgba);
	wlr_scene_rect_set_size(rect, width, height);
	wlr_scene_node_set_position(&rect->node, x, y);
	wlr_scene_rect_set_color(rect, rgba);
	wlr_scene_node_set_enabled(&rect->node, true);
}

static void weld_place_center(struct wlr_scene_rect *rect, bool vertical,
		int across_center, int along_center, int across, int along,
		uint32_t colour, float alpha) {
	weld_place(rect, vertical, across_center,
		along_center - along / 2, along, across, colour, alpha);
}

/* The drawn frame edge against the seam line: the logical frame has already
 * snapped flush, but a warp model can leave the grid behind it. No model means
 * the drawn edge is the logical one, on the line already. */
#define WELD_TOUCH_PX 0.5

static bool weld_touches(struct wm *wm, const struct weld_contact *contact,
		bool motion) {
	struct client *client = find_client(wm, contact->client_id);
	if (client == NULL) {
		return true;
	}
	// On the motion that reports the seam the warp model has not stepped to
	// the snapped box yet: wait for the next frame, which reads the drawn edge
	if (motion && wm->warp.model != NULL && wm->warp.client == client) {
		return false;
	}
	return warp_seam_gap(wm, client, contact->vertical, contact->line,
			contact->start, contact->end) <= WELD_TOUCH_PX;
}

static void weld_destroy_tree(struct wm *wm) {
	struct weld_state *w = &wm->weld;
	if (w->tree != NULL) {
		wlr_scene_node_destroy(&w->tree->node);
	}
	w->tree = NULL;
	w->halo = NULL;
	w->core = NULL;
	for (int i = 0; i < WELD_TRAIL_PIECES; i++) {
		w->trail_halo[i] = NULL;
		w->trail_core[i] = NULL;
	}
	for (int i = 0; i < 2; i++) {
		w->bloom_halo[i] = NULL;
		w->bloom_core[i] = NULL;
	}
	for (int i = 0; i < WELD_MAX_SPARKS; i++) {
		w->spark[i] = NULL;
	}
	w->spark_count = 0;
}

static bool weld_start(struct wm *wm, const struct weld_contact *contact) {
	struct weld_state *w = &wm->weld;
	weld_destroy_tree(wm);
	w->contact = *contact;
	w->contact_valid = contact->valid;
	if (!contact->valid || contact->end - contact->start < 1) {
		return false;
	}
	int duration = wm->animation_ms[ANIMATION_SNAP];
	if (wm->snap_anim != SNAP_ANIM_WELD || duration <= 0) {
		return false;
	}
	w->duration_ms = duration;
	w->trail_ms = wm->weld_trail < 0 ? 0 : wm->weld_trail;
	w->vertical = contact->vertical;
	w->line = contact->line;
	w->start = contact->start;
	w->end = contact->end;
	w->start_ms = animation_now(wm);

	struct wlr_scene_tree *tree = wlr_scene_tree_create(&wm->scene->tree);
	if (tree == NULL) {
		return false;
	}
	w->tree = tree;
	wlr_scene_node_raise_to_top(&tree->node);

	bool ok = true;
	for (int i = 0; i < WELD_TRAIL_PIECES && ok; i++) {
		w->trail_halo[i] = weld_rect(tree);
		w->trail_core[i] = weld_rect(tree);
		ok = w->trail_halo[i] != NULL && w->trail_core[i] != NULL;
	}
	w->halo = weld_rect(tree);
	w->core = weld_rect(tree);
	ok = ok && w->halo != NULL && w->core != NULL;
	for (int i = 0; i < 2 && ok; i++) {
		w->bloom_halo[i] = weld_rect(tree);
		w->bloom_core[i] = weld_rect(tree);
		ok = w->bloom_halo[i] != NULL && w->bloom_core[i] != NULL;
	}
	int sparks = wm->weld_sparks;
	if (sparks < 0) {
		sparks = 0;
	}
	if (sparks > WELD_MAX_SPARKS) {
		sparks = WELD_MAX_SPARKS;
	}
	w->spark_count = sparks;
	for (int i = 0; i < sparks && ok; i++) {
		w->spark[i] = weld_rect(tree);
		ok = w->spark[i] != NULL;
	}
	if (!ok) {
		weld_destroy_tree(wm);
		return false;
	}
	(void)weld_update(wm);
	return true;
}

void weld_drag_begin(struct wm *wm) {
	weld_clear(wm);
}

void weld_clear(struct wm *wm) {
	weld_destroy_tree(wm);
	memset(&wm->weld.contact, 0, sizeof(wm->weld.contact));
	memset(&wm->weld.pending, 0, sizeof(wm->weld.pending));
	wm->weld.contact_valid = false;
	wm->weld.pending_valid = false;
}

void weld_drag_contact(struct wm *wm, const struct weld_contact *contact) {
	struct weld_state *w = &wm->weld;
	if (contact == NULL || !contact->valid
			|| contact->end - contact->start < 1) {
		if (w->contact_valid || w->tree != NULL || w->pending_valid) {
			weld_clear(wm);
		}
		return;
	}
	// The same seam while the pointer slides along it is the same weld: the
	// front does not start again on every motion
	if (w->contact_valid && w->contact.other_id == contact->other_id
			&& w->contact.client_id == contact->client_id
			&& w->contact.vertical == contact->vertical
			&& w->contact.line == contact->line) {
		return;
	}
	if (w->pending_valid && w->pending.other_id == contact->other_id
			&& w->pending.client_id == contact->client_id
			&& w->pending.vertical == contact->vertical
			&& w->pending.line == contact->line) {
		w->pending = *contact;
	} else {
		// A new seam: whatever was drawing or waiting on the old one goes
		if (w->tree != NULL || w->contact_valid || w->pending_valid) {
			weld_destroy_tree(wm);
			memset(&w->contact, 0, sizeof(w->contact));
			w->contact_valid = false;
			w->pending_valid = false;
		}
		w->pending = *contact;
		w->pending_valid = true;
	}
	if (weld_touches(wm, &w->pending, true)) {
		struct weld_contact start = w->pending;
		w->pending_valid = false;
		weld_start(wm, &start);
	}
}

bool weld_update(struct wm *wm) {
	struct weld_state *w = &wm->weld;
	if (w->tree == NULL) {
		if (!w->pending_valid) {
			return false;
		}
		if (!weld_touches(wm, &w->pending, false)) {
			// The warp springs are still closing the gap: keep asking for
			// frames so the seam starts the frame the drawn edges meet
			return true;
		}
		struct weld_contact contact = w->pending;
		w->pending_valid = false;
		weld_start(wm, &contact);
		if (w->tree == NULL) {
			return false;
		}
	}
	int64_t elapsed = animation_now(wm) - w->start_ms;
	if (elapsed < 0) {
		elapsed = 0;
	}
	int64_t total = (int64_t)w->duration_ms + (int64_t)w->trail_ms;
	if (elapsed >= total) {
		weld_destroy_tree(wm);
		return false;
	}
	int length = w->end - w->start;
	if (length < 1) {
		weld_destroy_tree(wm);
		return false;
	}

	float progress = (float)elapsed / (float)w->duration_ms;
	if (progress > 1.0f) {
		progress = 1.0f;
	}
	int segments = wm->weld_segments;
	if (segments < 1) {
		segments = 1;
	}
	if (segments > 64) {
		segments = 64;
	}
	// The stepped curve: the front holds at a segment and jumps to the next
	// at the segment boundary, never a smooth run
	int step = (int)(progress * (float)segments);
	if (step < 0) {
		step = 0;
	}
	if (step > segments) {
		step = segments;
	}
	float front_frac = (float)step / (float)segments;
	int front_pos = w->start
		+ (int)(front_frac * (float)length + 0.5f);
	if (front_pos < w->start) {
		front_pos = w->start;
	}
	if (front_pos > w->end) {
		front_pos = w->end;
	}

	float flicker = (float)wm->weld_flicker / 100.0f;
	if (flicker < 0.0f) {
		flicker = 0.0f;
	}
	if (flicker > 1.0f) {
		flicker = 1.0f;
	}
	uint64_t tick = (uint64_t)(elapsed / 12);
	float noise = weld_noise((tick + 1) * 0x9e3779b97f4a7c15ULL
		^ (uint64_t)step * 0xbf58476d1ce4e5b9ULL);
	float gain = 1.0f - flicker * 0.8f * noise;
	if (gain < 0.05f) {
		gain = 0.05f;
	}

	float front_fade = 1.0f;
	if (elapsed > w->duration_ms) {
		if (w->trail_ms > 0) {
			front_fade = expf(-4.0f
				* (float)(elapsed - w->duration_ms) / (float)w->trail_ms);
		} else {
			front_fade = 0.0f;
		}
	}

	// The trail behind the front: each piece cools from the core colour to
	// the halo colour, with an exponential decay over `weld_trail` ms
	for (int i = 0; i < WELD_TRAIL_PIECES; i++) {
		int a0 = w->start
			+ (int)((float)i / WELD_TRAIL_PIECES * (float)length + 0.5f);
		int a1 = w->start
			+ (int)((float)(i + 1) / WELD_TRAIL_PIECES * (float)length + 0.5f);
		if (a1 <= a0) {
			a1 = a0 + 1;
		}
		if (a1 > w->end) {
			a1 = w->end;
		}
		int draw_end = a1 < front_pos ? a1 : front_pos;
		if (draw_end <= a0 || w->trail_ms <= 0) {
			wlr_scene_node_set_enabled(&w->trail_halo[i]->node, false);
			wlr_scene_node_set_enabled(&w->trail_core[i]->node, false);
			continue;
		}
		float along = ((float)i + 0.5f) / (float)WELD_TRAIL_PIECES;
		int pass_step = (int)(along * (float)segments + 0.9999f);
		if (pass_step < 1) {
			pass_step = 1;
		}
		if (pass_step > segments) {
			pass_step = segments;
		}
		int64_t pass_ms = (int64_t)((float)pass_step / (float)segments
			* (float)w->duration_ms + 0.5f);
		int64_t age = elapsed - pass_ms;
		if (age < 0) {
			age = 0;
		}
		float x = (float)age / (float)w->trail_ms;
		float halo_decay = expf(-3.0f * x);
		float core_decay = expf(-7.0f * x);
		int len = draw_end - a0;
		weld_place(w->trail_halo[i], w->vertical, w->line, a0, len, 9,
			wm->weld_halo, 0.55f * halo_decay * gain);
		weld_place(w->trail_core[i], w->vertical, w->line, a0, len, 3,
			wm->weld_core, 0.85f * core_decay * gain);
	}

	// The incandescent point at the front, with its halo
	float front_gain = gain * front_fade;
	weld_place_center(w->halo, w->vertical, w->line, front_pos, 12, 20,
		wm->weld_halo, 0.70f * front_gain);
	weld_place_center(w->core, w->vertical, w->line, front_pos, 5, 10,
		wm->weld_core, 0.95f * front_gain);

	// A short bloom at the corner the front starts from and at the far corner
	// when it arrives
	const int bloom_life = 140;
	for (int c = 0; c < 2; c++) {
		int64_t age = c == 0 ? elapsed : elapsed - w->duration_ms;
		int at = c == 0 ? w->start : w->end;
		if (age >= 0 && age < bloom_life && w->trail_ms > 0) {
			float fade = expf(-4.0f * (float)age / (float)bloom_life)
				* gain;
			weld_place_center(w->bloom_halo[c], w->vertical, w->line, at,
				22, 22, wm->weld_halo, 0.50f * fade);
			weld_place_center(w->bloom_core[c], w->vertical, w->line, at,
				10, 10, wm->weld_core, 0.80f * fade);
		} else {
			wlr_scene_node_set_enabled(&w->bloom_halo[c]->node, false);
			wlr_scene_node_set_enabled(&w->bloom_core[c]->node, false);
		}
	}

	// Sparks thrown perpendicular to the seam by the latest jump
	const int spark_life = 130;
	int64_t jump_ms = (int64_t)((float)step / (float)segments
		* (float)w->duration_ms + 0.5f);
	int64_t spark_age = elapsed - jump_ms;
	bool sparks_on = step > 0 && elapsed <= w->duration_ms
		&& spark_age >= 0 && spark_age < spark_life;
	int jump_pos = w->start
		+ (int)((float)step / (float)segments * (float)length + 0.5f);
	for (int i = 0; i < w->spark_count; i++) {
		if (!sparks_on) {
			wlr_scene_node_set_enabled(&w->spark[i]->node, false);
			continue;
		}
		uint64_t seed = ((uint64_t)step << 32)
			^ ((uint64_t)i + 1) * 0x9e3779b97f4a7c15ULL;
		float r1 = weld_noise(seed ^ 1);
		float r2 = weld_noise(seed ^ 2);
		float r3 = weld_noise(seed ^ 3);
		float side = (i % 2 == 0) ? 1.0f : -1.0f;
		float age = (float)spark_age;
		float across = side * (2.0f + (0.04f + r1 * 0.10f) * age);
		float along = (float)jump_pos + (r2 - 0.5f) * 10.0f
			+ (r3 - 0.5f) * 0.04f * age;
		int along_pos = (int)(along + 0.5f);
		if (along_pos < w->start) {
			along_pos = w->start;
		}
		if (along_pos > w->end) {
			along_pos = w->end;
		}
		float fade = (1.0f - age / (float)spark_life) * gain;
		weld_place_center(w->spark[i], w->vertical,
			w->line + (int)across, along_pos, 3, 3,
			wm->weld_halo, 0.85f * fade);
	}
	return true;
}
