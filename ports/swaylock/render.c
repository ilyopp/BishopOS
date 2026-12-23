#include <wayland-client.h>
#include "log.h"
#include "loop.h"
#include "swaylock.h"
#include "greet.h"

#define BACKDROP "/usr/share/backgrounds/bishop/backdrop"
#define SIZES 4

static struct picture picture;
static struct screen screen;
static struct {
	long w, h;
	unsigned int *px;
} backs[SIZES];

static const unsigned int *back(long w, long h)
{
	static int next;
	long y;
	int i;
	for (i = 0; i < SIZES; i++)
		if (backs[i].px && backs[i].w == w && backs[i].h == h)
			return backs[i].px;
	i = next++ % SIZES;
	free(backs[i].px);
	backs[i].w = w;
	backs[i].h = h;
	if (!(backs[i].px = calloc(w * h, 4)))
		return NULL;
	for (y = 0; picture.w && y < h; y++)
		picture_line(&picture, &screen, y, backs[i].px + y * w);
	return backs[i].px;
}

static void tick(void *data)
{
	struct swaylock_state *state = data;
	loop_add_timer(state->eventloop, (60 - time(NULL) % 60) * 1000 + 50, tick, state);
	damage_state(state);
}

static void setup(struct swaylock_state *state)
{
	static int ready;
	if (ready++)
		return;
	screen.var[8] = 16;
	screen.var[11] = 8;
	screen.var[14] = 0;
	picture_read(&picture, BACKDROP);
	if (greet_open() < 0)
		swaylock_log(LOG_ERROR, "The font of the lock screen is missing");
	loop_add_timer(state->eventloop, (60 - time(NULL) % 60) * 1000 + 50, tick, state);
}

static void draw(struct swaylock_state *state, struct pool_buffer *buffer)
{
	long i, size = (long)buffer->width * buffer->height;
	unsigned int *px = buffer->data;
	const unsigned int *base;
	const char *c;
	struct passwd *pw;
	float x, y;
	int dots = 0;
	screen.w = buffer->width;
	screen.h = buffer->height;
	if ((base = back(screen.w, screen.h)))
		memcpy(px, base, size * 4);
	else
		memset(px, 0, size * 4);
	greet_size(&screen, px);
	x = greet.wide * 0.103f;
	y = (greet.high - 1080) / 2;
	greet_status();
	for (c = state->password.buffer; c < state->password.buffer + state->password.len; c++)
		dots += (*c & 0xc0) != 0x80;
	if (!dots && state->input_state == INPUT_STATE_IDLE && state->auth_state == AUTH_STATE_IDLE) {
		greet_clock(x, y + 560, 190, 34);
		greet_text(&greet.text, 18, x + 4, greet.high - 60, greet.w->unlock, 176);
	} else {
		pw = getpwuid(getuid());
		greet_clock(x, y + 330, 150, 30);
		greet_who(x, y + 560, pw ? pw->pw_name : "?", account_open, dots,
			  state->auth_state == AUTH_STATE_INVALID ? NOTE_WRONG : state->xkb.caps_lock ? NOTE_CAPS : NOTE_NONE);
	}
	for (i = 0; i < size; i++)
		px[i] |= 0xff000000;
}

static void framed(void *data, struct wl_callback *callback, uint32_t when)
{
	struct swaylock_surface *surface = data;
	(void)when;
	wl_callback_destroy(callback);
	surface->frame = NULL;
	render(surface);
}

static const struct wl_callback_listener frames = { .done = framed };

void render(struct swaylock_surface *surface)
{
	struct swaylock_state *state = surface->state;
	struct pool_buffer *buffer;
	uint32_t w = surface->width * surface->scale, h = surface->height * surface->scale;
	if (!w || !h || !surface->dirty || surface->frame)
		return;
	setup(state);
	if ((buffer = get_next_buffer(state->shm, surface->indicator_buffers, w, h))) {
		draw(state, buffer);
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
