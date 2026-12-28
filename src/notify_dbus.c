#define _POSIX_C_SOURCE 200809L

#include "wm.h"

#include <stdint.h>
#include <wayland-server-core.h>

#ifdef HAVE_DBUS

#include <dbus/dbus.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wlr/util/log.h>

/* The second way in: `notify-send`, a bar, or any program that talks to the
 * session bus. The toast is the WM's own node, drawn by src/notify.c; what is
 * added here is the name every notification client knows
 * (`org.freedesktop.Notifications`) and the four methods the interface has.
 *
 * The name is taken without REPLACE_EXISTING on purpose: a session that already
 * runs a notification daemon keeps it, because that daemon is what the session
 * was set up around — ours is for the sessions that have none, not a second
 * toast on top of a working one. Failing to get it, or failing to reach a bus at
 * all, is a log line and nothing else: the channel's `notify` is still there. */

#define NOTIFY_PATH "/org/freedesktop/Notifications"
#define NOTIFY_INTERFACE "org.freedesktop.Notifications"
#define NOTIFY_NAME "org.freedesktop.Notifications"

/* A notification is a title and a body, or one line when the body is empty: the
 * one line keeps the dash between them for the history and the log, and the card
 * itself takes the two apart again. A message longer than this is cut: a plate
 * scaled down to nothing is not a message either */
#define NOTIFY_TEXT_MAX 512

/* The biggest picture a client may hand over, on a side: an icon on a plate is
 * twenty-four pixels, and a client's buffer is a message someone else's code
 * asked for. 256 is generous and small enough to decode without a thought */
#define NOTIFY_IMAGE_MAX 256

struct notify_bus {
	struct wm *wm;
	DBusConnection *connection;
	// The bus's fd, in this compositor's event loop: what is ready to be read
	// is what wakes it
	struct wl_event_source *source;
	// The id the last notification on screen has, and the one the next gets: an
	// id is how a client replaces or closes the message it sent
	uint32_t shown_id;
	uint32_t next_id;
	// The action a click on the plate means — the pair the client called
	// `default` — and whether the notification on screen has one. An empty key
	// is a message that only has a close
	char action_key[64];
	bool has_action;
};

/* The bus's own end, in this compositor's event loop: a read that is ready is
 * handed to the bus, and whatever it queued is dispatched. This compositor waits
 * in one loop for everything, so the bus is one more fd in it — and the bus
 * library is used the way its own documentation describes that (`read_write`),
 * not through its watch objects, which want to be told about the same fd a
 * second time */
static int notify_bus_fd(int fd, uint32_t mask, void *data) {
	struct notify_bus *bus = data;

	if (!dbus_connection_read_write(bus->connection, 0)) {
		// The bus went away: its fd is closed with it, and the name went with the
		// daemon. A session that outlives its bus loses the notifications on it
		// and nothing else
		wlr_log(WLR_INFO, "wet: the session bus disconnected: notifications on "
			"it are over, the channel's remain");
		wl_event_source_remove(bus->source);
		bus->source = NULL;
		return 0;
	}
	while (dbus_connection_get_dispatch_status(bus->connection)
			== DBUS_DISPATCH_DATA_REMAINS) {
		dbus_connection_dispatch(bus->connection);
	}
	return 0;
}

static void notify_bus_send(struct notify_bus *bus, DBusMessage *reply) {
	if (reply != NULL) {
		dbus_connection_send(bus->connection, reply, NULL);
		dbus_message_unref(reply);
	}
	// Nothing is waiting on the writable side of this connection: what is sent
	// is written now, and the fd is watched for reading
	dbus_connection_flush(bus->connection);
}

/* The reply a call that did not work gets: D-Bus clients report the error by
 * name, and a name they do not know is a failure they can still print */
static void notify_bus_error(struct notify_bus *bus, DBusMessage *message,
		const char *name, const char *text) {
	DBusMessage *reply = dbus_message_new_error(message, name, text);
	notify_bus_send(bus, reply);
}

/* `image-data` — `(iiibiiay)`: width, height, rowstride, has_alpha,
 * bits_per_sample, channels, the bytes. libnotify spells it ARGB32 in network
 * byte order (A, R, G, B) at 8 bits and four channels, and that is what is read:
 * another depth or channel count is refused rather than guessed, because a
 * picture that is almost right is a picture nobody asked for. The pixels are
 * turned into the plate's own word — premultiplied ARGB8888, which is what
 * `lib/icon` hands over and what pixman's a8r8g8b8 expects — so that the two
 * sources draw through one path */
static void notify_bus_image(DBusMessageIter *value, struct notify_detail *detail) {
	DBusMessageIter fields;
	if (dbus_message_iter_get_arg_type(value) != DBUS_TYPE_STRUCT) {
		return;
	}
	dbus_message_iter_recurse(value, &fields);
	dbus_int32_t width = 0, height = 0, rowstride = 0;
	dbus_bool_t has_alpha = 0;
	dbus_int32_t depth = 0, channels = 0;
	if (dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_INT32) {
		return;
	}
	dbus_message_iter_get_basic(&fields, &width);
	if (!dbus_message_iter_next(&fields)
			|| dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_INT32) {
		return;
	}
	dbus_message_iter_get_basic(&fields, &height);
	if (!dbus_message_iter_next(&fields)
			|| dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_INT32) {
		return;
	}
	dbus_message_iter_get_basic(&fields, &rowstride);
	if (!dbus_message_iter_next(&fields)
			|| dbus_message_iter_get_arg_type(&fields)
				!= DBUS_TYPE_BOOLEAN) {
		return;
	}
	dbus_message_iter_get_basic(&fields, &has_alpha);
	if (!dbus_message_iter_next(&fields)
			|| dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_INT32) {
		return;
	}
	dbus_message_iter_get_basic(&fields, &depth);
	if (!dbus_message_iter_next(&fields)
			|| dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_INT32) {
		return;
	}
	dbus_message_iter_get_basic(&fields, &channels);
	if (width <= 0 || height <= 0 || width > NOTIFY_IMAGE_MAX
			|| height > NOTIFY_IMAGE_MAX || depth != 8 || channels != 4
			|| rowstride < width * 4) {
		return;
	}
	if (!dbus_message_iter_next(&fields)
			|| dbus_message_iter_get_arg_type(&fields) != DBUS_TYPE_ARRAY) {
		return;
	}
	DBusMessageIter bytes;
	dbus_message_iter_recurse(&fields, &bytes);
	unsigned char *data = NULL;
	int count = 0;
	dbus_message_iter_get_fixed_array(&bytes, &data, &count);
	// The last row needs its pixels and not its whole stride
	if (data == NULL || count < (int)((size_t)(height - 1) * rowstride
			+ (size_t)width * 4)) {
		return;
	}
	uint32_t *pixels = calloc((size_t)width * (size_t)height, sizeof(*pixels));
	if (pixels == NULL) {
		return;
	}
	for (int y = 0; y < height; y++) {
		const unsigned char *row = data + (size_t)y * (size_t)rowstride;
		for (int x = 0; x < width; x++) {
			const unsigned char *in = row + (size_t)x * 4;
			unsigned alpha = has_alpha ? in[0] : 255;
			pixels[(size_t)y * (size_t)width + (size_t)x] = (uint32_t)alpha << 24
				| (uint32_t)((in[1] * alpha + 127) / 255) << 16
				| (uint32_t)((in[2] * alpha + 127) / 255) << 8
				| (uint32_t)((in[3] * alpha + 127) / 255);
		}
	}
	detail->image = pixels;
	detail->image_width = width;
	detail->image_height = height;
}

/* GetCapabilities: what this server can do, and nothing it cannot. Actions, a
 * picture and an urgency are there — the plate is clickable, draws the client's
 * icon or the pixels it hands over, and has a critical colour — and mark-up and
 * persistence are not: the plate draws plain text (a card when there is a body)
 * and the message goes when its clock says */
static DBusMessage *notify_bus_capabilities(DBusMessage *call) {
	DBusMessage *reply = dbus_message_new_method_return(call);
	if (reply == NULL) {
		return NULL;
	}
	DBusMessageIter arguments, array;
	dbus_message_iter_init_append(reply, &arguments);
	if (!dbus_message_iter_open_container(&arguments, DBUS_TYPE_ARRAY,
			DBUS_TYPE_STRING_AS_STRING, &array)) {
		dbus_message_unref(reply);
		return NULL;
	}
	// `actions` is the one a browser insists on: Firefox offers the person a
	// "default" action on every notification it sends, and a server that cannot
	// take one gets no notification at all. The plate is clickable, so the
	// capability is not a claim it cannot keep
	const char *capabilities[] = { "actions", "body", "icon-static" };
	for (size_t i = 0; i < sizeof(capabilities) / sizeof(capabilities[0]); i++) {
		const char *capability = capabilities[i];
		if (!dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING,
				&capability)) {
			dbus_message_unref(reply);
			return NULL;
		}
	}
	dbus_message_iter_close_container(&arguments, &array);
	return reply;
}

static DBusMessage *notify_bus_server_information(DBusMessage *call) {
	DBusMessage *reply = dbus_message_new_method_return(call);
	if (reply == NULL) {
		return NULL;
	}
	DBusMessageIter array;
	// The name, the vendor, the version and the interface's own version: the
	// spec's 1.2 is what the four methods below implement
	const char *values[] = { "wet", "wet-wm", "0.1", "1.2" };
	dbus_message_iter_init_append(reply, &array);
	for (size_t i = 0; i < sizeof(values) / sizeof(values[0]); i++) {
		if (!dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING,
				&values[i])) {
			dbus_message_unref(reply);
			return NULL;
		}
	}
	return reply;
}

/* Notify: the summary and the body on one plate (a card when there is a body),
 * the id the client gets back, and the timeout it asked for. A timeout of 0 is
 * "never expires" and a negative one is the server's default, which is the
 * config's `notify_timeout` — the same clock the channel's message gets */
static void notify_bus_notify(struct notify_bus *bus, DBusMessage *message) {
	struct wm *wm = bus->wm;
	DBusMessageIter arguments;
	if (!dbus_message_iter_init(message, &arguments)
			|| dbus_message_iter_get_arg_type(&arguments) != DBUS_TYPE_STRING) {
		notify_bus_error(bus, message, DBUS_ERROR_INVALID_ARGS,
			"Notify needs an application name first");
		return;
	}
	const char *app_name = NULL;
	dbus_message_iter_get_basic(&arguments, &app_name);
	// The signature is `susssasa{sv}i`: the application, the id to replace, the
	// icon, the summary, the body, the actions, the hints and the timeout
	if (!dbus_message_iter_next(&arguments)) {
		notify_bus_error(bus, message, DBUS_ERROR_INVALID_ARGS,
			"Notify is missing an argument");
		return;
	}
	dbus_uint32_t replaces = 0;
	if (dbus_message_iter_get_arg_type(&arguments) == DBUS_TYPE_UINT32) {
		dbus_message_iter_get_basic(&arguments, &replaces);
	}
	if (!dbus_message_iter_next(&arguments)) {
		notify_bus_error(bus, message, DBUS_ERROR_INVALID_ARGS,
			"Notify is missing an argument");
		return;
	}
	// `app_icon`: the icon the client hands over, a path or a name. It is the
	// second source, after `desktop-entry` — an entry names the thing itself
	const char *app_icon = "";
	if (dbus_message_iter_get_arg_type(&arguments) == DBUS_TYPE_STRING) {
		dbus_message_iter_get_basic(&arguments, &app_icon);
	}
	if (!dbus_message_iter_next(&arguments)) {
		notify_bus_error(bus, message, DBUS_ERROR_INVALID_ARGS,
			"Notify is missing an argument");
		return;
	}
	const char *summary = "";
	if (dbus_message_iter_get_arg_type(&arguments) == DBUS_TYPE_STRING) {
		dbus_message_iter_get_basic(&arguments, &summary);
	}
	dbus_message_iter_next(&arguments);
	const char *body = "";
	if (dbus_message_iter_get_arg_type(&arguments) == DBUS_TYPE_STRING) {
		dbus_message_iter_get_basic(&arguments, &body);
	}
	// The actions are one flat list of strings, a key and then the label a
	// person would see: `["default", "Activate"]` is one action. Only the
	// `default` key is used here — a click on the plate means that one, and the
	// rest of it is the menu a bar draws, not this
	bus->has_action = false;
	bus->action_key[0] = '\0';
	dbus_message_iter_next(&arguments); // the actions
	if (dbus_message_iter_get_arg_type(&arguments) == DBUS_TYPE_ARRAY) {
		DBusMessageIter actions;
		bool key = true;
		dbus_message_iter_recurse(&arguments, &actions);
		while (dbus_message_iter_get_arg_type(&actions) == DBUS_TYPE_STRING) {
			const char *text = NULL;
			dbus_message_iter_get_basic(&actions, &text);
			if (key && text != NULL && strcmp(text, "default") == 0) {
				snprintf(bus->action_key, sizeof(bus->action_key), "%s",
					text);
				bus->has_action = true;
			}
			key = !key;
			if (!dbus_message_iter_next(&actions)) {
				break;
			}
		}
	}
	// The hints: a dictionary, and two of them are drawn. `urgency` — a byte,
	// 0 low, 1 normal, 2 critical — is the plate's colour, and `desktop-entry`
	// is the client's name for itself, which is where the plate's icon comes
	// from. The icon as pixels (`image-data`) is not drawn: what a client hands
	// over here is decoded by the theme library, and that is files
	enum notify_urgency urgency = NOTIFY_NORMAL;
	// Built here rather than after the hints, because the hints fill it: the
	// pixels go straight into it
	struct notify_detail detail = { 0 };
	const char *desktop_entry = NULL;
	const char *sound_file = NULL;
	const char *sound_name = NULL;
	bool suppress_sound = false;
	dbus_message_iter_next(&arguments);
	if (dbus_message_iter_get_arg_type(&arguments) == DBUS_TYPE_ARRAY) {
		DBusMessageIter hints;
		dbus_message_iter_recurse(&arguments, &hints);
		while (dbus_message_iter_get_arg_type(&hints) == DBUS_TYPE_DICT_ENTRY) {
			DBusMessageIter entry, value;
			dbus_message_iter_recurse(&hints, &entry);
			const char *key = NULL;
			dbus_message_iter_get_basic(&entry, &key);
			dbus_message_iter_next(&entry);
			dbus_message_iter_recurse(&entry, &value);
			if (key != NULL && strcmp(key, "urgency") == 0
					&& dbus_message_iter_get_arg_type(&value) == DBUS_TYPE_BYTE) {
				uint8_t hint = 0;
				dbus_message_iter_get_basic(&value, &hint);
				// Anything above the three the spec has is a client calling
				// names: `critical` is the one meaning something is wrong
				if (hint <= NOTIFY_CRITICAL) {
					urgency = (enum notify_urgency)hint;
				}
			} else if (key != NULL && strcmp(key, "desktop-entry") == 0
					&& dbus_message_iter_get_arg_type(&value)
						== DBUS_TYPE_STRING) {
				const char *entry_name = NULL;
				dbus_message_iter_get_basic(&value, &entry_name);
				desktop_entry = entry_name;
			} else if (key != NULL && strcmp(key, "sound-file") == 0
					&& dbus_message_iter_get_arg_type(&value)
						== DBUS_TYPE_STRING) {
				dbus_message_iter_get_basic(&value, &sound_file);
			} else if (key != NULL && strcmp(key, "sound-name") == 0
					&& dbus_message_iter_get_arg_type(&value)
						== DBUS_TYPE_STRING) {
				dbus_message_iter_get_basic(&value, &sound_name);
			} else if (key != NULL && (strcmp(key, "image-data") == 0
					|| strcmp(key, "image_data") == 0)) {
				notify_bus_image(&value, &detail);
			} else if (key != NULL && strcmp(key, "suppress-sound") == 0
					&& dbus_message_iter_get_arg_type(&value)
						== DBUS_TYPE_BOOLEAN) {
				dbus_bool_t silent = false;
				dbus_message_iter_get_basic(&value, &silent);
				suppress_sound = silent;
			}
			if (!dbus_message_iter_next(&hints)) {
				break;
			}
		}
	}
	dbus_message_iter_next(&arguments); // the timeout, and the last argument
	dbus_int32_t expire_timeout = -1;
	if (dbus_message_iter_get_arg_type(&arguments) == DBUS_TYPE_INT32) {
		dbus_message_iter_get_basic(&arguments, &expire_timeout);
	}
	// The entry is the client's own name for itself; a client that sends no
	// hint has only the application name, and the icon lookup takes it as the
	// theme's name for the same thing
	const char *app_id = desktop_entry != NULL && desktop_entry[0] != '\0'
		? desktop_entry : app_name;

	char text[NOTIFY_TEXT_MAX];
	if (body[0] != '\0') {
		snprintf(text, sizeof(text), "%s — %s", summary, body);
	} else {
		snprintf(text, sizeof(text), "%s", summary);
	}

	// The id: a replace keeps the one the client already has, otherwise the
	// next number this session hands out — never zero, which means "new"
	uint32_t id = replaces != 0 && replaces == bus->shown_id ? replaces
		: ++bus->next_id;
	bus->shown_id = id;

	DBusMessage *reply = dbus_message_new_method_return(message);
	DBusMessageIter array;
	dbus_message_iter_init_append(reply, &array);
	dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32, &id);
	notify_bus_send(bus, reply);

	detail.title = summary;
	detail.body = body;
	detail.app_id = app_id;
	detail.app_icon = app_icon;
	detail.sound_file = sound_file;
	detail.sound_name = sound_name;
	detail.suppress_sound = suppress_sound;
	notify_show(wm, text, urgency, &detail);
	// Drawn by now: the pixels were the bus message's, copied for the one call
	free(detail.image);
	// The clock the client asked for, instead of the config's: 0 is a message
	// that stays until something closes it, and a negative one leaves the
	// default in place
	if (wm->notify.timer != NULL) {
		if (expire_timeout == 0) {
			wl_event_source_timer_update(wm->notify.timer, 0);
		} else if (expire_timeout > 0) {
			wl_event_source_timer_update(wm->notify.timer,
				(int)expire_timeout);
		}
	}
}

static void notify_bus_close(struct notify_bus *bus, DBusMessage *message) {
	DBusMessageIter arguments;
	dbus_uint32_t id = 0;

	if (!dbus_message_iter_init(message, &arguments)
			|| dbus_message_iter_get_arg_type(&arguments)
				!= DBUS_TYPE_UINT32) {
		notify_bus_error(bus, message, DBUS_ERROR_INVALID_ARGS,
			"CloseNotification needs an id");
		return;
	}
	dbus_message_iter_get_basic(&arguments, &id);
	notify_bus_send(bus, dbus_message_new_method_return(message));
	// An id that is not the message on screen is a notification that already
	// went: the spec says nothing about it, and there is nothing to close
	if (id == 0 || id != bus->shown_id) {
		return;
	}
	notify_hide(bus->wm);
	notify_bus_closed(bus->wm, 3);
}

static DBusHandlerResult notify_bus_message(DBusConnection *connection,
		DBusMessage *message, void *data) {
	struct notify_bus *bus = data;

	if (dbus_message_get_type(message) != DBUS_MESSAGE_TYPE_METHOD_CALL
			|| !dbus_message_has_interface(message, NOTIFY_INTERFACE)) {
		return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
	}
	if (dbus_message_has_member(message, "GetCapabilities")) {
		notify_bus_send(bus, notify_bus_capabilities(message));
		return DBUS_HANDLER_RESULT_HANDLED;
	}
	if (dbus_message_has_member(message, "GetServerInformation")) {
		notify_bus_send(bus, notify_bus_server_information(message));
		return DBUS_HANDLER_RESULT_HANDLED;
	}
	if (dbus_message_has_member(message, "Notify")) {
		notify_bus_notify(bus, message);
		return DBUS_HANDLER_RESULT_HANDLED;
	}
	if (dbus_message_has_member(message, "CloseNotification")) {
		notify_bus_close(bus, message);
		return DBUS_HANDLER_RESULT_HANDLED;
	}
	return DBUS_HANDLER_RESULT_NOT_YET_HANDLED;
}

static const DBusObjectPathVTable notify_bus_vtable = {
	.message_function = notify_bus_message,
};

bool notify_bus_init(struct wm *wm) {
	DBusError error;
	dbus_error_init(&error);
	DBusConnection *connection = dbus_bus_get_private(DBUS_BUS_SESSION,
		&error);
	if (connection == NULL) {
		// No bus is a session started without one, and the log is the whole of
		// what there is to say: the channel's `notify` does not need a bus
		wlr_log(WLR_INFO, "wet: no session bus for notifications (%s)",
			dbus_error_is_set(&error) && error.message != NULL
				? error.message : "unavailable");
		dbus_error_free(&error);
		return false;
	}
	// The connection is the session's, and the compositor's exit is not the
	// bus's: a disconnect is handled where the connection is used
	dbus_connection_set_exit_on_disconnect(connection, FALSE);

	// Without REPLACE_EXISTING: see the top of the file
	int reply = dbus_bus_request_name(connection, NOTIFY_NAME,
		DBUS_NAME_FLAG_DO_NOT_QUEUE, &error);
	if (dbus_error_is_set(&error)
			|| reply != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER) {
		wlr_log(WLR_INFO, "wet: %s belongs to another daemon, and the "
			"notifications on the bus stay with it", NOTIFY_NAME);
		dbus_error_free(&error);
		dbus_connection_close(connection);
		dbus_connection_unref(connection);
		return false;
	}

	struct notify_bus *bus = calloc(1, sizeof(*bus));
	if (bus == NULL) {
		dbus_connection_close(connection);
		dbus_connection_unref(connection);
		return false;
	}
	bus->wm = wm;
	bus->connection = connection;
	if (!dbus_connection_register_object_path(connection, NOTIFY_PATH,
			&notify_bus_vtable, bus)) {
		wlr_log(WLR_ERROR, "wet: cannot claim %s on the bus", NOTIFY_PATH);
		free(bus);
		dbus_connection_close(connection);
		dbus_connection_unref(connection);
		return false;
	}
	// Before anything is read: the bus's fd belongs to this event loop, which is
	// the one that is waited on
	int fd = -1;
	if (!dbus_connection_get_unix_fd(connection, &fd) || fd < 0) {
		wlr_log(WLR_ERROR, "wet: the bus connection has no fd to wait on");
		dbus_connection_unregister_object_path(connection, NOTIFY_PATH);
		free(bus);
		dbus_connection_close(connection);
		dbus_connection_unref(connection);
		return false;
	}
	bus->source = wl_event_loop_add_fd(
		wl_display_get_event_loop(wm->display), fd, WL_EVENT_READABLE,
		notify_bus_fd, bus);
	if (bus->source == NULL) {
		wlr_log(WLR_ERROR, "wet: cannot wait on the bus");
		dbus_connection_unregister_object_path(connection, NOTIFY_PATH);
		free(bus);
		dbus_connection_close(connection);
		dbus_connection_unref(connection);
		return false;
	}
	wm->notify.bus = bus;
	wlr_log(WLR_INFO, "wet: %s on the session bus", NOTIFY_NAME);
	return true;
}

void notify_bus_fini(struct wm *wm) {
	struct notify_bus *bus = wm->notify.bus;
	if (bus == NULL) {
		return;
	}
	wm->notify.bus = NULL;
	// The fd's source is this event loop's, and the loop is gone with the
	// display: it goes first
	if (bus->source != NULL) {
		wl_event_source_remove(bus->source);
		bus->source = NULL;
	}
	dbus_connection_unregister_object_path(bus->connection, NOTIFY_PATH);
	dbus_connection_close(bus->connection);
	dbus_connection_unref(bus->connection);
	free(bus);
}

/* A click on the plate, as the bus hears it: the default action's key, and the
 * client does the rest (a browser focuses the tab the message came from). Sent
 * once — a second click is a message that is already gone */
void notify_bus_activate(struct wm *wm) {
	struct notify_bus *bus = wm->notify.bus;

	if (bus == NULL || bus->shown_id == 0 || !bus->has_action) {
		return;
	}
	bus->has_action = false;
	DBusMessage *signal = dbus_message_new_signal(NOTIFY_PATH,
		NOTIFY_INTERFACE, "ActionInvoked");
	if (signal == NULL) {
		return;
	}
	dbus_uint32_t id = bus->shown_id;
	const char *key = bus->action_key;
	DBusMessageIter array;
	dbus_message_iter_init_append(signal, &array);
	dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32, &id);
	dbus_message_iter_append_basic(&array, DBUS_TYPE_STRING, &key);
	notify_bus_send(bus, signal);
}

/* The toast is gone and a client put it there: the bus says so, which is how a
 * bar knows the notification it counts is no longer on the screen. Reason 1 is
 * the clock (expired), 2 is a click on the plate, 3 is CloseNotification */
void notify_bus_closed(struct wm *wm, uint32_t reason) {
	struct notify_bus *bus = wm->notify.bus;

	if (bus == NULL || bus->shown_id == 0) {
		return;
	}
	DBusMessage *signal = dbus_message_new_signal(NOTIFY_PATH,
		NOTIFY_INTERFACE, "NotificationClosed");
	if (signal == NULL) {
		return;
	}
	DBusMessageIter array;
	dbus_message_iter_init_append(signal, &array);
	dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32,
		&bus->shown_id);
	dbus_message_iter_append_basic(&array, DBUS_TYPE_UINT32, &reason);
	notify_bus_send(bus, signal);
	bus->shown_id = 0;
	bus->has_action = false;
}

#else

/* Built without a bus (`-Ddbus=disabled`, or libdbus-1 not found): the channel's
 * `notify` is the only way in, and the toast is the same one */
bool notify_bus_init(struct wm *wm) {
	return false;
}

void notify_bus_fini(struct wm *wm) {
}

void notify_bus_closed(struct wm *wm, uint32_t reason) {
}

void notify_bus_activate(struct wm *wm) {
}

#endif
