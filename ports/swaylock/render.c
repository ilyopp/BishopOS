#include <poll.h>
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
	screen.var[8] = 16;
	screen.var[11] = 8;
	screen.var[14] = 0;
	picture_read(&picture, BACKDROP);
	if (greet_open() < 0)
		swaylock_log(LOG_ERROR, "The font of the lock screen is missing");
	greet_sense();
	greet_move(MOVE_IN);
	if ((fd = greet_power()) >= 0)
		loop_add_fd(state->eventloop, fd, POLLIN, news, state);
	if ((fd = greet_links()) >= 0)
		loop_add_fd(state->eventloop, fd, POLLIN, news, state);
	loop_add_timer(state->eventloop, (30 - time(NULL) % 30) * 1000 + 50, tick, state);
}

static void draw(struct swaylock_state *state, struct pool_buffer *buffer)
{
	long i, size = (long)buffer->width * buffer->height;
	unsigned int *px = buffer->data;
	const unsigned int *base;
	const char *c;
	struct passwd *pw;
	static int asked, typed, wrong;
	float x, y, p, in;
	int dots = 0, ask, bad = state->auth_state == AUTH_STATE_INVALID;
	screen.w = buffer->width;
	screen.h = buffer->height;
	if ((base = back(screen.w, screen.h)))
		memcpy(px, base, size * 4);
	else
		memset(px, 0, size * 4);
	greet_size(&screen, px);
	x = greet.wide * 0.103f;
	y = (greet.high - 1080) / 2;
	for (c = state->password.buffer; c < state->password.buffer + state->password.len; c++)
		dots += (*c & 0xc0) != 0x80;
	ask = dots || state->input_state != INPUT_STATE_IDLE || state->auth_state != AUTH_STATE_IDLE;
	if (ask != asked)
		greet_move(MOVE_ASK);
	if (dots > typed)
		greet_move(MOVE_DOT);
	if (bad && !wrong)
		greet_move(MOVE_SHAKE);
	asked = ask;
	typed = dots;
	wrong = bad;
	p = ask ? greet_ease(MOVE_ASK) : 1 - greet_ease(MOVE_ASK);
	greet.fade = in = greet_ease(MOVE_IN);
	greet_status();
	greet_clock(x, y + 560 - 230 * p, 190 - 40 * p, 34 - 4 * p);
	greet.fade = in * (1 - p);
	if (p < 1)
		greet_text(&greet.text, 18, x + 4, greet.high - 60, greet.w->unlock, 176);
	greet.fade = in * p;
	if (p > 0) {
		pw = getpwuid(getuid());
		greet_who(x, y + 560 + 16 * (1 - p), pw ? pw->pw_name : "?", account_open, dots,
			  bad ? NOTE_WRONG : state->xkb.caps_lock ? NOTE_CAPS : NOTE_NONE);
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
	surface->dirty |= greet_busy();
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
