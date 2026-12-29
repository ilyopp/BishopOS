#include <poll.h>
#include <wayland-client.h>
#include <wayland-cursor.h>
#include <xkbcommon/xkbcommon-keysyms.h>
#include "seat.h"
#include "log.h"
#include "loop.h"
#include "swaylock.h"
#include "lock.h"

static int over, faced;
static struct swaylock_surface *under;
static int late;

static void check(void *data)
{
	late--;
	if (greet_sense())
		damage_state(data);
}

static void news(int fd, short mask, void *data)
{
	struct swaylock_state *state = data;
	(void)mask;
	greet_drain(fd);
	if (greet_sense())
		damage_state(state);
	if (late <= 0) {
		late = 2;
		loop_add_timer(state->eventloop, 1000, check, state);
		loop_add_timer(state->eventloop, 4000, check, state);
	}
}

static void tick(void *data)
{
	static long minute;
	struct swaylock_state *state = data;
	loop_add_timer(state->eventloop, (30 - time(NULL) % 30) * 1000 + 50, tick, state);
	if (greet_sense() || time(NULL) / 60 != minute)
		damage_state(state);
	minute = time(NULL) / 60;
}

static void setup(struct swaylock_state *state)
{
	static int ready;
	int fd;
	if (ready++)
		return;
	if (lock_setup() < 0)
		swaylock_log(LOG_ERROR, "The font of the lock screen is missing");
	if ((fd = greet_power()) >= 0)
		loop_add_fd(state->eventloop, fd, POLLIN, news, state);
	if ((fd = greet_links()) >= 0)
		loop_add_fd(state->eventloop, fd, POLLIN, news, state);
	loop_add_timer(state->eventloop, (30 - time(NULL) % 30) * 1000 + 50, tick, state);
}

static void wake(struct swaylock_state *state)
{
	if (!faced && state->input_state == INPUT_STATE_IDLE)
		swaylock_handle_key(state, XKB_KEY_Shift_L, 0);
}

void pointer_leave(void)
{
	under = NULL;
	over = 0;
}

void pointer_enter(struct swaylock_state *state, struct wl_pointer *pointer, uint32_t serial, struct wl_surface *wanted)
{
	static struct wl_cursor_theme *theme;
	static struct wl_surface *face;
	static int scale;
	struct swaylock_surface *surface;
	struct wl_cursor *cursor;
	under = NULL;
	wl_list_for_each(surface, &state->surfaces, link)
		if (surface->surface == wanted)
			under = surface;
	if (!face)
		face = wl_compositor_create_surface(state->compositor);
	if (under && under->scale != scale) {
		if (theme)
			wl_cursor_theme_destroy(theme);
		theme = wl_cursor_theme_load(NULL, 24 * under->scale, state->shm);
		scale = under->scale;
	}
	if (theme && face && (cursor = wl_cursor_theme_get_cursor(theme, "left_ptr"))) {
		struct wl_cursor_image *image = cursor->images[0];
		wl_surface_set_buffer_scale(face, scale);
		wl_surface_attach(face, wl_cursor_image_get_buffer(image), 0, 0);
		wl_surface_damage_buffer(face, 0, 0, INT32_MAX, INT32_MAX);
		wl_surface_commit(face);
		wl_pointer_set_cursor(pointer, serial, face, image->hotspot_x / scale, image->hotspot_y / scale);
	}
}

void pointer_move(struct swaylock_state *state, double x, double y)
{
	struct swaylock_surface *surface;
	int now = 0;
	wl_list_for_each(surface, &state->surfaces, link)
		now |= surface == under;
	if (!now || !under->width || !under->height)
		return;
	wake(state);
	now = faced && lock_over(under->width, under->height, x, y);
	if (now == over)
		return;
	over = now;
	damage_state(state);
}

void pointer_press(struct swaylock_state *state)
{
	if (over && faced)
		swaylock_handle_key(state, XKB_KEY_Return, 0);
	else
		wake(state);
}

static void draw(struct swaylock_state *state, struct pool_buffer *buffer)
{
	const char *c;
	int dots = 0;
	for (c = state->password.buffer; c < state->password.buffer + state->password.len; c++)
		dots += (*c & 0xc0) != 0x80;
	faced = dots || state->input_state != INPUT_STATE_IDLE || state->auth_state != AUTH_STATE_IDLE;
	over = over && faced;
	lock_page(buffer->data, buffer->width, buffer->height, dots, faced,
		  state->auth_state == AUTH_STATE_INVALID ? NOTE_WRONG : state->xkb.caps_lock ? NOTE_CAPS : NOTE_NONE, over, account_open);
}

static void framed(void *data, struct wl_callback *callback, uint32_t when)
{
	struct swaylock_surface *surface = data;
	(void)when;
	wl_callback_destroy(callback);
	surface->frame = NULL;
	surface->dirty |= greet_busy();
	render(surface);
}

static const struct wl_callback_listener frames = { .done = framed };

void render(struct swaylock_surface *surface)
{
	struct swaylock_state *state = surface->state;
	struct swaylock_surface *other;
	struct pool_buffer *buffer;
	int busy;
	uint32_t w = surface->width * surface->scale, h = surface->height * surface->scale;
	if (!w || !h || !surface->dirty || surface->frame)
		return;
	setup(state);
	if ((buffer = get_next_buffer(state->shm, surface->indicator_buffers, w, h))) {
		busy = greet_busy();
		draw(state, buffer);
		if (busy && !greet_busy())
			wl_list_for_each(other, &state->surfaces, link)
				other->dirty |= other->frame != NULL;
		wl_surface_set_buffer_scale(surface->surface, surface->scale);
		wl_surface_attach(surface->surface, buffer->buffer, 0, 0);
		wl_surface_damage_buffer(surface->surface, 0, 0, INT32_MAX, INT32_MAX);
		surface->dirty = false;
	} else if (!surface->last_buffer_width)
		return;
	surface->last_buffer_width = w;
	surface->frame = wl_surface_frame(surface->surface);
	wl_callback_add_listener(surface->frame, &frames, surface);
	wl_surface_commit(surface->surface);
}
