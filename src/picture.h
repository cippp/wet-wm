/*
 * A picture from `lib/icon` as a buffer the scene can sample.
 *
 * `lib/icon` hands over premultiplied ARGB8888 pixels and nothing more — it draws
 * no scene node and knows nothing about where a picture goes, so that it stays a
 * decoder with a unit test of its own. The step from its pixels to a
 * `wlr_buffer` is the WM's, and both plates that show a picture (the launcher bar
 * and the menu) take it here: one buffer per picture, locked by the scene nodes
 * that draw it, and scaled by the GPU to wherever a node places it — which is why
 * an icon is decoded at the size the theme installed and not at the row's.
 */

#pragma once

struct icon_image;
struct wlr_buffer;

/* The image's pixels move into the buffer, and the caller's copy is empty
 * afterwards: the buffer is the picture from now on. NULL when there is no
 * memory, which is a row without a picture and not a fatal error. */
struct wlr_buffer *picture_buffer(struct icon_image *image);
