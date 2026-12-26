#define _GNU_SOURCE
#include <errno.h>
#include <fcntl.h>
#include <locale.h>
#include <math.h>
#include <dirent.h>
#include <poll.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/inotify.h>
#include <sys/mman.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/time.h>
#include <sys/timerfd.h>
#include <sys/un.h>
#include <linux/input-event-codes.h>
#include <pango/pangocairo.h>
#include <wayland-client.h>
#include <lua.h>
#include <lauxlib.h>
#include <lualib.h>
#include "layer.h"
#include "shape.h"
#include "shell.h"

#define BARS 8
#define CELLS 128
#define FEEDS 64
#define LATERS 256
#define PATIENCE 30000

struct out {
	struct wl_output *wl;
	struct out *next;
	uint32_t id;
	int scale;
	char name[64];
};

struct bar {
	int ref, bottom, height, margin;
};

struct cell {
	double x, y, w, h, icon, pad;
	char *text;
};

struct view {
	struct bar *bar;
	struct out *out;
	struct view *next;
	struct wl_surface *surface;
	struct zwlr_layer_surface_v1 *layer;
	struct xdg_surface *xdg;
	struct xdg_popup *popup;
	struct view *parent;
	const void *mark;
	int panel, from, span, askw, askh;
	struct cell cells[CELLS];
	int n, items, w, h, over;
	uint64_t hash;
	long long due;
};

struct feed {
	int fd, ref, lines;
	pid_t pid;
	long long due;
	char *buf;
	size_t len, size;
	unsigned serial;
};

struct later {
	long long due;
	int ref;
	struct later *next;
};

static struct wl_display *display;
static struct wl_compositor *compositor;
static struct wl_shm *shm;
static struct zwlr_layer_shell_v1 *shell;
static struct wp_cursor_shape_manager_v1 *shapes;
static struct wp_cursor_shape_device_v1 *cursor;
static struct wl_pointer *pointer;
static struct out *outs;
static struct xdg_wm_base *base;
static struct wl_seat *seat;
static struct view *views, *under, *pop;
static double px, py, gx, gy, scrolled;
static uint32_t entered;
static struct bar bars[BARS];
static struct feed feeds[FEEDS];
static struct later *laters;
static unsigned serials;
static int nbars, dirty, ready, drawing;
static lua_State *L;
static char config[4096], fault[512];
static const char *asked;
static cairo_t *scratch;

static long long clock_of(clockid_t which)
{
	struct timespec t;
	clock_gettime(which, &t);
	return t.tv_sec * 1000LL + t.tv_nsec / 1000000;
}

static void warn(const char *text)
{
	static char last[512];
	if (!strncmp(last, text, sizeof last - 1))
		return;
	snprintf(last, sizeof last, "%s", text);
	fprintf(stderr, "mitre: %s\n", text);
}

static int trace(lua_State *l)
{
	const char *text = lua_tostring(l, 1);
	luaL_traceback(l, l, text ? text : "error", 1);
	return 1;
}

static int call(int args, int results)
{
	int base = lua_gettop(L) - args, bad;
	lua_pushcfunction(L, trace);
	lua_insert(L, base);
	bad = lua_pcall(L, args, results, base) != LUA_OK;
	if (bad) {
		warn(lua_tostring(L, -1));
		lua_pop(L, 1);
		while (results-- > 0)
			lua_pushnil(L);
	}
	lua_remove(L, base);
	return bad ? -1 : 0;
}

static void raw(int at, const char *key)
{
	at = lua_absindex(L, at);
	lua_pushstring(L, key);
	lua_rawget(L, at);
}

static void field(int at, const char *key, struct view *v)
{
	at = lua_absindex(L, at);
	lua_getfield(L, at, key);
	if (lua_isfunction(L, -1)) {
		lua_pushstring(L, v->out->name);
		call(1, 1);
	}
}

static double number(int at, const char *key, struct view *v, double other)
{
	double n;
	field(at, key, v);
	n = lua_isnumber(L, -1) ? lua_tonumber(L, -1) : other;
	lua_pop(L, 1);
	return isfinite(n) ? n : other;
}

static int color(cairo_t *c, const char *s)
{
	unsigned v[4] = { 0, 0, 0, 255 };
	int n;
	if (!s || *s++ != '#')
		return -1;
	n = strlen(s);
	if (strspn(s, "0123456789abcdefABCDEF") != (size_t)n || (n != 3 && n != 6 && n != 8))
		return -1;
	if (n == 3) {
		sscanf(s, "%1x%1x%1x", v, v + 1, v + 2);
		v[0] *= 17, v[1] *= 17, v[2] *= 17;
	} else
		sscanf(s, "%2x%2x%2x%2x", v, v + 1, v + 2, v + 3);
	cairo_set_source_rgba(c, v[0] / 255.0, v[1] / 255.0, v[2] / 255.0, v[3] / 255.0);
	return 0;
}

static int paint(cairo_t *c, int at, const char *key, struct view *v, int over)
{
	int ok = -1;
	at = lua_absindex(L, at);
	if (over) {
		lua_getfield(L, at, "hover");
		if (lua_istable(L, -1)) {
			field(-1, key, v);
			ok = color(c, lua_tostring(L, -1));
			lua_pop(L, 1);
		}
		lua_pop(L, 1);
	}
	if (ok < 0) {
		field(at, key, v);
		ok = color(c, lua_tostring(L, -1));
		lua_pop(L, 1);
	}
	return ok;
}

static void box(cairo_t *c, double x, double y, double w, double h, double r)
{
	if (r > w / 2)
		r = w / 2;
	if (r > h / 2)
		r = h / 2;
	cairo_new_path(c);
	if (r <= 0) {
		cairo_rectangle(c, x, y, w, h);
		return;
	}
	cairo_arc(c, x + w - r, y + r, r, -M_PI / 2, 0);
	cairo_arc(c, x + w - r, y + h - r, r, 0, M_PI / 2);
	cairo_arc(c, x + r, y + h - r, r, M_PI / 2, M_PI);
	cairo_arc(c, x + r, y + r, r, M_PI, M_PI * 1.5);
	cairo_close_path(c);
}

static PangoLayout *layout(cairo_t *c, const char *font, const char *text)
{
	PangoLayout *p = pango_cairo_create_layout(c);
	PangoFontDescription *d = pango_font_description_from_string(font);
	pango_layout_set_font_description(p, d);
	pango_layout_set_single_paragraph_mode(p, 1);
	pango_layout_set_text(p, g_utf8_validate(text, -1, NULL) ? text : "?", -1);
	pango_font_description_free(d);
	return p;
}

static void font(int item, struct view *v, char *to, size_t size)
{
	const char *s;
	field(item, "font", v);
	if (!lua_isstring(L, -1)) {
		lua_pop(L, 1);
		lua_rawgeti(L, LUA_REGISTRYINDEX, v->bar->ref);
		lua_getfield(L, -1, "font");
		lua_remove(L, -2);
	}
	s = lua_tostring(L, -1);
	snprintf(to, size, "%s", s ? s : "sans 10");
	lua_pop(L, 1);
}

static cairo_t *canvas(lua_State *l)
{
	cairo_t **c = luaL_checkudata(l, 1, "canvas");
	if (!*c)
		luaL_error(l, "the canvas only works inside draw");
	if (color(*c, luaL_checkstring(l, 2)) < 0)
		luaL_error(l, "not a color: %s", lua_tostring(l, 2));
	return *c;
}

static int canvas_fill(lua_State *l)
{
	cairo_t *c = canvas(l);
	box(c, luaL_checknumber(l, 3), luaL_checknumber(l, 4), luaL_checknumber(l, 5), luaL_checknumber(l, 6), luaL_optnumber(l, 7, 0));
	cairo_fill(c);
	return 0;
}

static int canvas_frame(lua_State *l)
{
	cairo_t *c = canvas(l);
	double t = luaL_checknumber(l, 3);
	box(c, luaL_checknumber(l, 4) + t / 2, luaL_checknumber(l, 5) + t / 2, luaL_checknumber(l, 6) - t, luaL_checknumber(l, 7) - t,
	    luaL_optnumber(l, 8, 0));
	cairo_set_line_width(c, t);
	cairo_stroke(c);
	return 0;
}

static void points(lua_State *l, cairo_t *c, int from)
{
	int i, n = lua_gettop(l);
	cairo_new_path(c);
	for (i = from; i + 1 <= n; i += 2)
		cairo_line_to(c, luaL_checknumber(l, i), luaL_checknumber(l, i + 1));
}

static int canvas_line(lua_State *l)
{
	cairo_t *c = canvas(l);
	cairo_set_line_width(c, luaL_checknumber(l, 3));
	cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
	cairo_set_line_join(c, CAIRO_LINE_JOIN_ROUND);
	points(l, c, 4);
	cairo_stroke(c);
	return 0;
}

static int canvas_shape(lua_State *l)
{
	cairo_t *c = canvas(l);
	points(l, c, 3);
	cairo_close_path(c);
	cairo_fill(c);
	return 0;
}

static int canvas_ring(lua_State *l)
{
	cairo_t *c = canvas(l);
	double from = luaL_optnumber(l, 7, 0), to = luaL_optnumber(l, 8, 360);
	cairo_set_line_width(c, luaL_checknumber(l, 3));
	cairo_set_line_cap(c, CAIRO_LINE_CAP_ROUND);
	cairo_new_path(c);
	cairo_arc(c, luaL_checknumber(l, 4), luaL_checknumber(l, 5), luaL_checknumber(l, 6), (from - 90) * M_PI / 180, (to - 90) * M_PI / 180);
	cairo_stroke(c);
	return 0;
}

static int canvas_text(lua_State *l)
{
	cairo_t *c = canvas(l);
	double x = luaL_checknumber(l, 3), y = luaL_checknumber(l, 4);
	const char *text = luaL_checkstring(l, 5);
	PangoLayout *p = layout(c, luaL_optstring(l, 6, "sans 10"), text);
	cairo_move_to(c, x, y);
	pango_cairo_show_layout(c, p);
	g_object_unref(p);
	return 0;
}

static void add(struct view *v)
{
	struct cell *k = &v->cells[v->n];
	char name[128];
	const char *text;
	double every, least;
	int item = lua_gettop(L), draw, empty, w = 0, h;
	if (lua_isstring(L, item)) {
		lua_newtable(L);
		lua_insert(L, item);
		lua_setfield(L, item, "text");
	}
	if (!lua_istable(L, item) || v->n == CELLS) {
		lua_pop(L, 1);
		return;
	}
	every = number(item, "every", v, 0);
	if (every > 0) {
		long long step = every < 0.05 ? 50 : every * 1000, t = clock_of(CLOCK_REALTIME);
		t += step - t % step;
		if (!v->due || t < v->due)
			v->due = t;
	}
	field(item, "text", v);
	text = lua_tostring(L, -1);
	lua_getfield(L, item, "draw");
	draw = lua_isfunction(L, -1);
	lua_getfield(L, item, "text");
	empty = !text && (!draw || !lua_isnil(L, -1));
	lua_pop(L, 2);
	if (empty) {
		lua_pop(L, 2);
		return;
	}
	k->text = strdup(text ? text : "");
	lua_pop(L, 1);
	if (!k->text) {
		lua_pop(L, 1);
		return;
	}
	if (*k->text) {
		PangoLayout *p;
		font(item, v, name, sizeof name);
		p = layout(scratch, name, k->text);
		pango_layout_get_pixel_size(p, &w, &h);
		g_object_unref(p);
	}
	k->icon = draw ? number(item, "width", v, v->h) : 0;
	k->pad = number(item, "padding", v, 8);
	k->y = 0;
	k->h = number(item, "height", v, 0);
	k->w = 2 * k->pad + w + k->icon + (draw && w ? number(item, "gap", v, 6) : 0);
	least = number(item, "min", v, 0);
	if (k->w < least)
		k->w = least;
	lua_rawgeti(L, LUA_REGISTRYINDEX, v->items);
	lua_insert(L, item);
	lua_rawseti(L, item, ++v->n);
	lua_pop(L, 1);
}

static void gather(struct view *v, int bar, const char *section)
{
	int i, j, n, m, list;
	field(bar, section, v);
	list = lua_gettop(L);
	n = lua_istable(L, list) ? lua_rawlen(L, list) : 0;
	for (i = 1; i <= n; i++) {
		lua_rawgeti(L, list, i);
		if (lua_istable(L, -1)) {
			lua_getfield(L, -1, "items");
			if (lua_isnil(L, -1)) {
				lua_pop(L, 1);
				add(v);
				continue;
			}
			lua_pop(L, 1);
			field(-1, "items", v);
			m = lua_istable(L, -1) ? lua_rawlen(L, -1) : 0;
			for (j = 1; j <= m; j++) {
				lua_rawgeti(L, list + 2, j);
				add(v);
			}
			lua_settop(L, list);
		} else
			add(v);
	}
	lua_settop(L, list - 1);
}

static double place(struct view *v, int from, double x, double gap)
{
	int i;
	for (i = from; i < v->n; i++) {
		v->cells[i].x = x;
		x += v->cells[i].w + gap;
	}
	return i > from ? x - gap : x;
}

static void shift(struct view *v, int from, int to, double by)
{
	for (; from < to; from++)
		v->cells[from].x += by;
}

static void released(void *data, struct wl_buffer *b)
{
	(void)data;
	wl_buffer_destroy(b);
}

static const struct wl_buffer_listener buffer_events = { released };

static void show(struct view *v, cairo_surface_t *s, int scale)
{
	int w = cairo_image_surface_get_width(s), h = cairo_image_surface_get_height(s), fd;
	size_t i, size = (size_t)w * h * 4;
	const unsigned char *from = cairo_image_surface_get_data(s);
	uint64_t hash = 1469598103934665603ULL ^ size, word;
	struct wl_shm_pool *pool;
	struct wl_buffer *b;
	void *to;
	for (i = 0; i + 8 <= size; i += 8) {
		memcpy(&word, from + i, 8);
		hash = (hash ^ word) * 1099511628211ULL;
		hash ^= hash >> 29;
	}
	if (hash == v->hash)
		return;
	if ((fd = memfd_create("mitre", MFD_CLOEXEC)) < 0)
		return;
	if (ftruncate(fd, size) < 0 || (to = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0)) == MAP_FAILED) {
		close(fd);
		return;
	}
	memcpy(to, from, size);
	munmap(to, size);
	pool = wl_shm_create_pool(shm, fd, size);
	b = wl_shm_pool_create_buffer(pool, 0, w, h, w * 4, WL_SHM_FORMAT_ARGB8888);
	wl_shm_pool_destroy(pool);
	close(fd);
	wl_buffer_add_listener(b, &buffer_events, NULL);
	wl_surface_set_buffer_scale(v->surface, scale);
	wl_surface_attach(v->surface, b, 0, 0);
	wl_surface_damage_buffer(v->surface, 0, 0, w, h);
	wl_surface_commit(v->surface);
	v->hash = hash;
}

static void cell(cairo_t *c, struct view *v, int i)
{
	struct cell *k = &v->cells[i];
	double x = k->x + k->pad, inset;
	int item, over = i == v->over, w, h;
	char name[128];
	lua_rawgeti(L, LUA_REGISTRYINDEX, v->items);
	lua_rawgeti(L, -1, i + 1);
	item = lua_gettop(L);
	inset = number(item, "inset", v, 0);
	if (paint(c, item, "background", v, over) == 0) {
		box(c, k->x, k->y + inset, k->w, k->h - 2 * inset, number(item, "radius", v, 0));
		cairo_fill(c);
	}
	if (k->icon > 0) {
		cairo_t **u = lua_newuserdatauv(L, sizeof *u, 0);
		*u = c;
		luaL_setmetatable(L, "canvas");
		cairo_save(c);
		cairo_translate(c, x, k->y);
		lua_getfield(L, item, "draw");
		lua_pushvalue(L, item + 1);
		lua_pushnumber(L, k->icon);
		lua_pushnumber(L, k->h);
		lua_pushboolean(L, over);
		call(4, 0);
		*u = NULL;
		cairo_restore(c);
		x = k->x + k->w - k->pad;
	}
	if (*k->text) {
		PangoLayout *p;
		font(item, v, name, sizeof name);
		p = layout(c, name, k->text);
		pango_layout_get_pixel_size(p, &w, &h);
		if (v->panel)
			x = k->x + k->pad + (k->icon > 0 ? k->icon + number(item, "gap", v, 6) : 0);
		else if (k->icon > 0)
			x -= w;
		else
			x = k->x + (k->w - w) / 2;
		if (paint(c, item, "color", v, over) < 0) {
			lua_rawgeti(L, LUA_REGISTRYINDEX, v->bar->ref);
			if (paint(c, -1, "text", v, 0) < 0)
				color(c, "#ffffff");
			lua_pop(L, 1);
		}
		cairo_move_to(c, round(x), round(k->y + (k->h - h) / 2.0));
		pango_cairo_show_layout(c, p);
		g_object_unref(p);
	}
	lua_pop(L, lua_gettop(L) - item + 2);
}

static void forget(struct view *v)
{
	while (v->n)
		free(v->cells[--v->n].text);
	if (v->items)
		luaL_unref(L, LUA_REGISTRYINDEX, v->items);
	v->items = 0;
}

static int hit(struct view *v)
{
	int i;
	for (i = 0; i < v->n; i++)
		if (px >= v->cells[i].x && px < v->cells[i].x + v->cells[i].w && py >= v->cells[i].y && py < v->cells[i].y + v->cells[i].h)
			return i;
	return -1;
}

static void begin(struct view *v)
{
	forget(v);
	lua_newtable(L);
	v->items = luaL_ref(L, LUA_REGISTRYINDEX);
}

static double within(double x, double low, double high)
{
	return x > low ? x < high ? x : high : low;
}

static void column(struct view *v, int panel, int *w, int *h)
{
	double pad = number(panel, "padding", v, 8), gap = number(panel, "spacing", v, 2), row = number(panel, "row", v, 34);
	double wide = number(panel, "width", v, 0), y = pad;
	int i;
	gather(v, panel, "items");
	for (i = 0; i < v->n; i++) {
		struct cell *k = &v->cells[i];
		k->x = pad;
		k->y = y;
		if (k->h < 1)
			k->h = row;
		y += k->h + gap;
		if (k->w + 2 * pad > wide)
			wide = k->w + 2 * pad;
	}
	*w = ceil(within(wide, 1, 2048));
	*h = ceil(within(y - (v->n ? gap : 0) + pad, 1, 2048));
	for (i = 0; i < v->n; i++)
		v->cells[i].w = *w - 2 * pad;
}

static struct xdg_positioner *beside(struct view *v)
{
	struct xdg_positioner *p = xdg_wm_base_create_positioner(base);
	int down = !v->bar->bottom, middle = v->from + v->span / 2, way = middle * 3 < v->parent->w ? -1 : middle * 3 > v->parent->w * 2;
	xdg_positioner_set_size(p, v->askw, v->askh);
	xdg_positioner_set_anchor_rect(p, v->from, 0, v->span, v->parent->h);
	xdg_positioner_set_anchor(p, down ? (way < 0 ? XDG_POSITIONER_ANCHOR_BOTTOM_LEFT : way ? XDG_POSITIONER_ANCHOR_BOTTOM_RIGHT : XDG_POSITIONER_ANCHOR_BOTTOM)
					  : (way < 0 ? XDG_POSITIONER_ANCHOR_TOP_LEFT : way ? XDG_POSITIONER_ANCHOR_TOP_RIGHT : XDG_POSITIONER_ANCHOR_TOP));
	xdg_positioner_set_gravity(p, down ? (way < 0 ? XDG_POSITIONER_GRAVITY_BOTTOM_RIGHT : way ? XDG_POSITIONER_GRAVITY_BOTTOM_LEFT : XDG_POSITIONER_GRAVITY_BOTTOM)
					   : (way < 0 ? XDG_POSITIONER_GRAVITY_TOP_RIGHT : way ? XDG_POSITIONER_GRAVITY_TOP_LEFT : XDG_POSITIONER_GRAVITY_TOP));
	xdg_positioner_set_offset(p, 0, down ? 4 : -4);
	xdg_positioner_set_constraint_adjustment(p, XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_X | XDG_POSITIONER_CONSTRAINT_ADJUSTMENT_SLIDE_Y);
	return p;
}

static void compose(struct view *v)
{
	int bar, middle, right, i, scale = v->out->scale;
	double pad, gap, end, start, w, r;
	cairo_surface_t *s;
	cairo_t *c;
	v->due = 0;
	if (!v->w || !v->h)
		return;
	begin(v);
	lua_rawgeti(L, LUA_REGISTRYINDEX, v->panel ? v->panel : v->bar->ref);
	bar = lua_gettop(L);
	if (v->panel) {
		int wide, high;
		column(v, bar, &wide, &high);
		if ((wide != v->askw || high != v->askh) && xdg_popup_get_version(v->popup) >= 3) {
			struct xdg_positioner *p;
			v->askw = wide;
			v->askh = high;
			p = beside(v);
			xdg_popup_reposition(v->popup, p, 0);
			xdg_positioner_destroy(p);
			lua_pop(L, 1);
			return;
		}
	} else {
		pad = number(bar, "padding", v, 8);
		gap = number(bar, "spacing", v, 4);
		gather(v, bar, "left");
		end = place(v, 0, pad, gap);
		middle = v->n;
		gather(v, bar, "center");
		w = place(v, middle, 0, gap);
		right = v->n;
		gather(v, bar, "right");
		start = v->w - pad - place(v, right, 0, gap);
		shift(v, right, v->n, start);
		r = (v->w - w) / 2;
		if (r + w > start - gap)
			r = start - gap - w;
		if (r < end + gap)
			r = end + gap;
		shift(v, middle, right, round(r));
		for (i = 0; i < v->n; i++)
			v->cells[i].h = v->h;
	}
	v->over = v == under ? hit(v) : -1;
	s = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, v->w * scale, v->h * scale);
	c = cairo_create(s);
	cairo_scale(c, scale, scale);
	if (paint(c, bar, "color", v, 0) == 0) {
		box(c, 0, 0, v->w, v->h, number(bar, "radius", v, 0));
		cairo_fill(c);
	}
	if (v->panel && paint(c, bar, "border", v, 0) == 0) {
		cairo_set_line_width(c, 1);
		box(c, 0.5, 0.5, v->w - 1, v->h - 1, number(bar, "radius", v, 0));
		cairo_stroke(c);
	}
	for (i = 0; i < v->n; i++)
		cell(c, v, i);
	if (*fault && !v->panel) {
		PangoLayout *p = layout(c, "sans 10", fault);
		int tw, th;
		pango_layout_set_width(p, (v->w - 16) * PANGO_SCALE);
		pango_layout_set_ellipsize(p, PANGO_ELLIPSIZE_END);
		pango_layout_get_pixel_size(p, &tw, &th);
		color(c, "#7a1f1f");
		cairo_paint(c);
		color(c, "#ffffff");
		cairo_move_to(c, 8, (v->h - th) / 2);
		pango_cairo_show_layout(c, p);
		g_object_unref(p);
	}
	lua_pop(L, 1);
	cairo_destroy(c);
	cairo_surface_flush(s);
	if (cairo_surface_status(s) == CAIRO_STATUS_SUCCESS)
		show(v, s, scale);
	cairo_surface_destroy(s);
}

static int composed(lua_State *l)
{
	luaL_checkstack(l, 64, NULL);
	compose(lua_touserdata(l, 1));
	return 0;
}

static void update(struct view *v)
{
	drawing = 1;
	lua_pushcfunction(L, composed);
	lua_pushlightuserdata(L, v);
	call(1, 0);
	drawing = 0;
}

static void outside(lua_State *l)
{
	if (drawing)
		luaL_error(l, "not while the bar is drawn: do it from the settings, a timer or a click");
}

static void close_view(struct view *v)
{
	struct view **p = &views;
	if (pop && pop->parent == v)
		close_view(pop);
	while (*p && *p != v)
		p = &(*p)->next;
	if (*p)
		*p = v->next;
	if (under == v)
		under = NULL;
	if (pop == v)
		pop = NULL;
	forget(v);
	if (v->panel) {
		luaL_unref(L, LUA_REGISTRYINDEX, v->panel);
		xdg_popup_destroy(v->popup);
		xdg_surface_destroy(v->xdg);
	} else
		zwlr_layer_surface_v1_destroy(v->layer);
	wl_surface_destroy(v->surface);
	free(v);
}

static void configured(void *data, struct zwlr_layer_surface_v1 *layer, uint32_t serial, uint32_t w, uint32_t h)
{
	struct view *v = data;
	zwlr_layer_surface_v1_ack_configure(layer, serial);
	if (v->w != (int)w || v->h != (int)h)
		v->hash = 0;
	v->w = w < 16384 ? w : 16384;
	v->h = h < 4096 ? h : 4096;
	dirty = 1;
}

static void closed(void *data, struct zwlr_layer_surface_v1 *layer)
{
	(void)layer;
	close_view(data);
}

static const struct zwlr_layer_surface_v1_listener layer_events = { configured, closed };

static void popup_size(void *data, struct xdg_popup *p, int32_t x, int32_t y, int32_t w, int32_t h)
{
	struct view *v = data;
	(void)p, (void)x, (void)y;
	v->w = within(w, 1, 2048);
	v->h = within(h, 1, 2048);
}

static void popup_done(void *data, struct xdg_popup *p)
{
	(void)p;
	close_view(data);
}

static void popup_moved(void *data, struct xdg_popup *p, uint32_t token)
{
	(void)data, (void)p, (void)token;
}

static void popup_ready(void *data, struct xdg_surface *x, uint32_t serial)
{
	struct view *v = data;
	xdg_surface_ack_configure(x, serial);
	v->hash = 0;
	dirty = 1;
}

static const struct xdg_popup_listener popup_events = { popup_size, popup_done, popup_moved };
static const struct xdg_surface_listener xdg_events = { popup_ready };

static int measured(lua_State *l)
{
	struct view *v = lua_touserdata(l, 1);
	luaL_checkstack(l, 64, NULL);
	begin(v);
	lua_rawgeti(l, LUA_REGISTRYINDEX, v->panel);
	column(v, lua_gettop(l), &v->askw, &v->askh);
	return 0;
}

static void toggle(uint32_t serial)
{
	struct view *v, *on = under;
	struct xdg_positioner *p;
	const void *mark;
	int bad;
	lua_rawgeti(L, LUA_REGISTRYINDEX, on->items);
	lua_rawgeti(L, -1, on->over + 1);
	raw(-1, "panel");
	mark = lua_topointer(L, -1);
	if (pop) {
		int same = pop->mark == mark;
		close_view(pop);
		if (same) {
			lua_pop(L, 3);
			return;
		}
	}
	if (!base || !lua_istable(L, -1) || !(v = calloc(1, sizeof *v))) {
		lua_pop(L, 3);
		return;
	}
	raw(-1, "open");
	if (lua_isfunction(L, -1)) {
		lua_pushstring(L, on->out->name);
		call(1, 0);
	} else
		lua_pop(L, 1);
	v->panel = luaL_ref(L, LUA_REGISTRYINDEX);
	lua_pop(L, 2);
	v->bar = on->bar;
	v->out = on->out;
	v->parent = on;
	v->mark = mark;
	v->over = -1;
	v->from = on->cells[on->over].x;
	v->span = on->cells[on->over].w;
	drawing = 1;
	lua_pushcfunction(L, measured);
	lua_pushlightuserdata(L, v);
	bad = call(1, 0);
	drawing = 0;
	if (bad) {
		forget(v);
		luaL_unref(L, LUA_REGISTRYINDEX, v->panel);
		free(v);
		return;
	}
	v->surface = wl_compositor_create_surface(compositor);
	v->xdg = xdg_wm_base_get_xdg_surface(base, v->surface);
	p = beside(v);
	v->popup = xdg_surface_get_popup(v->xdg, NULL, p);
	xdg_positioner_destroy(p);
	zwlr_layer_surface_v1_get_popup(on->layer, v->popup);
	xdg_surface_add_listener(v->xdg, &xdg_events, v);
	xdg_popup_add_listener(v->popup, &popup_events, v);
	xdg_popup_grab(v->popup, seat, serial);
	wl_surface_commit(v->surface);
	v->next = views;
	views = pop = v;
	gx = px;
	gy = py;
}

static void open_view(struct bar *b, struct out *o)
{
	struct view *v;
	int i, n, wanted = 1, m = b->margin;
	lua_rawgeti(L, LUA_REGISTRYINDEX, b->ref);
	raw(-1, "outputs");
	if (lua_istable(L, -1)) {
		n = lua_rawlen(L, -1);
		for (wanted = 0, i = 1; i <= n; i++) {
			lua_rawgeti(L, -1, i);
			wanted |= lua_isstring(L, -1) && !strcmp(lua_tostring(L, -1), o->name);
			lua_pop(L, 1);
		}
	}
	lua_pop(L, 2);
	if (!wanted || !(v = calloc(1, sizeof *v)))
		return;
	v->bar = b;
	v->out = o;
	v->over = -1;
	v->surface = wl_compositor_create_surface(compositor);
	v->layer = zwlr_layer_shell_v1_get_layer_surface(shell, v->surface, o->wl, ZWLR_LAYER_SHELL_V1_LAYER_TOP, "mitre");
	zwlr_layer_surface_v1_set_size(v->layer, 0, b->height);
	zwlr_layer_surface_v1_set_anchor(v->layer, ZWLR_LAYER_SURFACE_V1_ANCHOR_LEFT | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT |
					 (b->bottom ? ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM : ZWLR_LAYER_SURFACE_V1_ANCHOR_TOP));
	zwlr_layer_surface_v1_set_margin(v->layer, b->bottom ? 0 : m, m, b->bottom ? m : 0, m);
	zwlr_layer_surface_v1_set_exclusive_zone(v->layer, b->height);
	zwlr_layer_surface_v1_add_listener(v->layer, &layer_events, v);
	wl_surface_commit(v->surface);
	v->next = views;
	views = v;
}

static void open_views(struct out *only)
{
	struct out *o;
	int i;
	for (o = outs; o; o = o->next)
		for (i = 0; i < nbars; i++)
			if ((!only || o == only) && *o->name)
				open_view(&bars[i], o);
}

static void drop(struct feed *f, int stop)
{
	if (f->fd < 0)
		return;
	close(f->fd);
	if (stop && f->pid > 0 && kill(-f->pid, SIGTERM) < 0)
		kill(f->pid, SIGTERM);
	free(f->buf);
	luaL_unref(L, LUA_REGISTRYINDEX, f->ref);
	memset(f, 0, sizeof *f);
	f->fd = -1;
}

static struct feed *feed(lua_State *l, int fd, pid_t pid, int lines)
{
	int i;
	for (i = 0; i < FEEDS && feeds[i].fd >= 0; i++)
		;
	if (i == FEEDS) {
		close(fd);
		if (pid > 0)
			kill(-pid, SIGTERM);
		luaL_error(l, "too many commands at once");
	}
	fcntl(fd, F_SETFL, fcntl(fd, F_GETFL) | O_NONBLOCK);
	feeds[i].fd = fd;
	feeds[i].pid = pid;
	feeds[i].lines = lines;
	feeds[i].serial = ++serials;
	if (!lines)
		feeds[i].due = clock_of(CLOCK_MONOTONIC) + PATIENCE;
	lua_pushvalue(l, 2);
	feeds[i].ref = luaL_ref(l, LUA_REGISTRYINDEX);
	return &feeds[i];
}

static pid_t spawn(const char *command, int out)
{
	pid_t pid = fork();
	if (pid)
		return pid;
	setsid();
	signal(SIGCHLD, SIG_DFL);
	signal(SIGPIPE, SIG_DFL);
	if (out >= 0)
		dup2(out, 1);
	execl("/bin/sh", "sh", "-c", command, (char *)NULL);
	_exit(127);
}

static int run(lua_State *l)
{
	outside(l);
	spawn(luaL_checkstring(l, 1), -1);
	return 0;
}

static int follow(lua_State *l, int lines)
{
	const char *command = luaL_checkstring(l, 1);
	pid_t pid;
	int p[2];
	outside(l);
	luaL_checktype(l, 2, LUA_TFUNCTION);
	if (pipe2(p, O_CLOEXEC) < 0)
		return luaL_error(l, "pipe: %s", strerror(errno));
	pid = spawn(command, p[1]);
	close(p[1]);
	if (pid < 0) {
		close(p[0]);
		return luaL_error(l, "fork: %s", strerror(errno));
	}
	feed(l, p[0], pid, lines);
	return 0;
}

static int capture(lua_State *l)
{
	return follow(l, 0);
}

static int watch(lua_State *l)
{
	return follow(l, 1);
}

static int listen_pipe(lua_State *l)
{
	const char *name = luaL_checkstring(l, 1), *dir = getenv("XDG_RUNTIME_DIR");
	char path[512];
	struct stat st;
	int fd;
	outside(l);
	luaL_checktype(l, 2, LUA_TFUNCTION);
	if (!dir || strchr(name, '/'))
		return 0;
	snprintf(path, sizeof path, "%s/%s", dir, name);
	mkfifo(path, 0600);
	if ((fd = open(path, O_RDWR | O_CLOEXEC | O_NONBLOCK | O_NOFOLLOW)) < 0)
		return 0;
	if (fstat(fd, &st) < 0 || !S_ISFIFO(st.st_mode))
		close(fd);
	else
		feed(l, fd, 0, 1);
	return 0;
}

static int dial(const char *path)
{
	struct sockaddr_un a = { .sun_family = AF_UNIX };
	struct timeval t = { 0, 500000 };
	int fd;
	if (strlen(path) >= sizeof a.sun_path || (fd = socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0)) < 0)
		return -1;
	strcpy(a.sun_path, path);
	setsockopt(fd, SOL_SOCKET, SO_RCVTIMEO, &t, sizeof t);
	setsockopt(fd, SOL_SOCKET, SO_SNDTIMEO, &t, sizeof t);
	if (connect(fd, (struct sockaddr *)&a, sizeof a) < 0) {
		close(fd);
		return -1;
	}
	return fd;
}

static int write_all(int fd, const char *s, size_t n)
{
	while (n) {
		ssize_t k = send(fd, s, n, MSG_NOSIGNAL);
		if (k < 0 && errno == EINTR)
			continue;
		if (k <= 0)
			return -1;
		s += k;
		n -= k;
	}
	return 0;
}

static int ask(lua_State *l)
{
	size_t n, limit = 1 << 22, total = 0;
	const char *path = luaL_checkstring(l, 1), *s = luaL_checklstring(l, 2, &n);
	unsigned char head[10];
	int header = luaL_optinteger(l, 3, 0), fd = dial(path);
	luaL_Buffer b;
	if (fd < 0)
		return 0;
	if (write_all(fd, s, n) < 0) {
		close(fd);
		return 0;
	}
	luaL_buffinit(l, &b);
	while (total < limit) {
		char part[4096];
		size_t want = sizeof part;
		ssize_t k;
		if (header && total < (size_t)header)
			want = header - total;
		k = read(fd, part, limit - total < want ? limit - total : want);
		if (k <= 0)
			break;
		if (header && total < sizeof head)
			memcpy(head + total, part, total + k < sizeof head ? (size_t)k : sizeof head - total);
		if (header && total < sizeof head && total + k >= sizeof head) {
			uint32_t size;
			memcpy(&size, head + 6, 4);
			if (size < limit - header)
				limit = header + size;
		}
		luaL_addlstring(&b, part, k);
		total += k;
	}
	close(fd);
	luaL_pushresult(&b);
	return 1;
}

static int attach(lua_State *l)
{
	size_t n;
	const char *path = luaL_checkstring(l, 1), *s = luaL_optlstring(l, 3, "", &n);
	int fd;
	outside(l);
	luaL_checktype(l, 2, LUA_TFUNCTION);
	if ((fd = dial(path)) < 0)
		return 0;
	if (write_all(fd, s, n) < 0) {
		close(fd);
		return 0;
	}
	feed(l, fd, 0, 2);
	lua_pushboolean(l, 1);
	return 1;
}

static int after(lua_State *l)
{
	double s = luaL_checknumber(l, 1);
	struct later *t;
	int n = 0;
	outside(l);
	luaL_checktype(l, 2, LUA_TFUNCTION);
	for (t = laters; t; t = t->next)
		n++;
	if (n >= LATERS)
		return luaL_error(l, "too many timers at once");
	if (!(s >= 0.01))
		s = 0.01;
	if (s > 1e9)
		s = 1e9;
	if (!(t = malloc(sizeof *t)))
		return luaL_error(l, "no memory");
	t->due = clock_of(CLOCK_MONOTONIC) + (long long)(s * 1000);
	lua_settop(l, 2);
	t->ref = luaL_ref(l, LUA_REGISTRYINDEX);
	t->next = laters;
	laters = t;
	return 0;
}

static int refresh(lua_State *l)
{
	(void)l;
	dirty = 1;
	return 0;
}

static int read_line(lua_State *l)
{
	FILE *f = fopen(luaL_checkstring(l, 1), "re");
	char text[4096];
	size_t n;
	if (!f)
		return 0;
	n = fread(text, 1, sizeof text, f);
	fclose(f);
	while (n && text[n - 1] == '\n')
		n--;
	lua_pushlstring(l, text, n);
	return 1;
}

static int list(lua_State *l)
{
	DIR *d = opendir(luaL_checkstring(l, 1));
	struct dirent *e;
	int n = 0;
	lua_newtable(l);
	while (d && (e = readdir(d)))
		if (*e->d_name != '.') {
			lua_pushstring(l, e->d_name);
			lua_rawseti(l, -2, ++n);
		}
	if (d)
		closedir(d);
	return 1;
}

static int make_bar(lua_State *l)
{
	struct bar *b = &bars[nbars];
	const char *where;
	luaL_checktype(l, 1, LUA_TTABLE);
	if (ready)
		return luaL_error(l, "bar only works while the settings are read");
	if (nbars == BARS)
		return luaL_error(l, "at most %d bars", BARS);
	lua_getfield(l, 1, "position");
	where = luaL_optstring(l, -1, "top");
	if (strcmp(where, "top") && strcmp(where, "bottom"))
		return luaL_error(l, "position is \"top\" or \"bottom\", not \"%s\"", where);
	b->bottom = *where == 'b';
	lua_getfield(l, 1, "height");
	b->height = luaL_optnumber(l, -1, 28);
	lua_getfield(l, 1, "margin");
	b->margin = luaL_optnumber(l, -1, 0);
	if (b->height < 1 || b->height > 1000 || b->margin < 0 || b->margin > 1000)
		return luaL_error(l, "height or margin out of range");
	lua_settop(l, 1);
	b->ref = luaL_ref(l, LUA_REGISTRYINDEX);
	nbars++;
	return 0;
}

static void stop(void)
{
	int i;
	while (views)
		close_view(views);
	for (i = 0; i < FEEDS; i++)
		drop(&feeds[i], 1);
	while (laters) {
		struct later *t = laters;
		laters = t->next;
		free(t);
	}
	if (L)
		lua_close(L);
	L = NULL;
	nbars = 0;
}

static int load(const char *path)
{
	static const luaL_Reg calls[] = { { "bar", make_bar }, { "run", run }, { "capture", capture }, { "watch", watch },
					  { "listen", listen_pipe }, { "ask", ask }, { "attach", attach }, { "after", after },
					  { "refresh", refresh }, { "read", read_line }, { "list", list }, { NULL, NULL } };
	static const luaL_Reg draws[] = { { "fill", canvas_fill }, { "frame", canvas_frame }, { "line", canvas_line }, { "shape", canvas_shape },
					  { "ring", canvas_ring }, { "text", canvas_text }, { NULL, NULL } };
	const char *base = getenv("MITRE_LIBRARY");
	stop();
	ready = 0;
	if (!(L = luaL_newstate()))
		return -1;
	luaL_openlibs(L);
	luaL_newmetatable(L, "canvas");
	luaL_newlib(L, draws);
	lua_setfield(L, -2, "__index");
	lua_pop(L, 1);
	lua_pushglobaltable(L);
	luaL_setfuncs(L, calls, 0);
	lua_pop(L, 1);
	if (luaL_dofile(L, base ? base : "/usr/share/mitre/library.lua") || (lua_settop(L, 0), path && luaL_dofile(L, path)) || (path && !nbars)) {
		const char *why = nbars || lua_type(L, -1) != LUA_TSTRING ? NULL : lua_tostring(L, -1);
		snprintf(fault, sizeof fault, "%s", why ? why : "the settings hold no bar");
		fprintf(stderr, "mitre: %s\n", fault);
		return -1;
	}
	lua_settop(L, 0);
	ready = 1;
	return 0;
}

static void find(void)
{
	const char *home = getenv("HOME"), *own = getenv("XDG_CONFIG_HOME"), *dirs = getenv("XDG_CONFIG_DIRS");
	char list[2048], *dir, *save;
	if (asked) {
		snprintf(config, sizeof config, "%s", asked);
		return;
	}
	if (own && *own)
		snprintf(config, sizeof config, "%s/mitre/mitre.lua", own);
	else
		snprintf(config, sizeof config, "%s/.config/mitre/mitre.lua", home ? home : "");
	if (access(config, R_OK) == 0)
		return;
	snprintf(list, sizeof list, "%s", dirs && *dirs ? dirs : "/etc/xdg");
	for (dir = strtok_r(list, ":", &save); dir; dir = strtok_r(NULL, ":", &save)) {
		snprintf(config, sizeof config, "%s/mitre/mitre.lua", dir);
		if (access(config, R_OK) == 0)
			return;
	}
	snprintf(config, sizeof config, "/etc/xdg/mitre/mitre.lua");
}

static void start(void)
{
	find();
	*fault = 0;
	if (load(config) < 0) {
		char why[sizeof fault];
		memcpy(why, fault, sizeof why);
		if (load(NULL) == 0) {
			ready = 0;
			if (luaL_dostring(L, "bar {}"))
				lua_pop(L, 1);
			ready = 1;
		}
		memcpy(fault, why, sizeof why);
	}
	open_views(NULL);
	dirty = 1;
}

static void look(int fd)
{
	const char *home = getenv("HOME"), *own = getenv("XDG_CONFIG_HOME");
	char dir[4096], *end;
	snprintf(dir, sizeof dir, "%s", config);
	if ((end = strrchr(dir, '/')))
		*end = 0;
	else
		strcpy(dir, ".");
	inotify_add_watch(fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE);
	if (asked)
		return;
	if (own && *own)
		snprintf(dir, sizeof dir, "%s/mitre", own);
	else
		snprintf(dir, sizeof dir, "%s/.config/mitre", home ? home : "");
	if (inotify_add_watch(fd, dir, IN_CLOSE_WRITE | IN_MOVED_TO | IN_DELETE) < 0) {
		*strrchr(dir, '/') = 0;
		inotify_add_watch(fd, dir, IN_CREATE | IN_MOVED_TO);
	}
}

static int changed(int fd)
{
	char buf[4096] __attribute__((aligned(8)));
	const char *name = strrchr(config, '/');
	int hit = 0;
	ssize_t n, i;
	name = name ? name + 1 : config;
	while ((n = read(fd, buf, sizeof buf)) > 0)
		for (i = 0; i < n;) {
			struct inotify_event *e = (void *)(buf + i);
			hit |= e->len && (!strcmp(e->name, name) || ((e->mask & IN_ISDIR) && !strcmp(e->name, "mitre")));
			i += sizeof *e + e->len;
		}
	return hit;
}

static void out_name(void *data, struct wl_output *wl, const char *name)
{
	struct out *o = data;
	(void)wl;
	snprintf(o->name, sizeof o->name, "%s", name);
}

static void out_scale(void *data, struct wl_output *wl, int32_t scale)
{
	struct out *o = data;
	(void)wl;
	o->scale = scale > 0 && scale < 9 ? scale : 1;
}

static void out_done(void *data, struct wl_output *wl)
{
	struct out *o = data;
	struct view *v;
	(void)wl;
	if (!L)
		return;
	for (v = views; v && v->out != o; v = v->next)
		;
	if (!v)
		open_views(o);
	dirty = 1;
}

static void out_geometry(void *d, struct wl_output *o, int32_t x, int32_t y, int32_t w, int32_t h, int32_t s, const char *a, const char *b, int32_t t)
{
	(void)d, (void)o, (void)x, (void)y, (void)w, (void)h, (void)s, (void)a, (void)b, (void)t;
}

static void out_mode(void *d, struct wl_output *o, uint32_t f, int32_t w, int32_t h, int32_t r)
{
	(void)d, (void)o, (void)f, (void)w, (void)h, (void)r;
}

static void out_description(void *d, struct wl_output *o, const char *s)
{
	(void)d, (void)o, (void)s;
}

static const struct wl_output_listener out_events = { out_geometry, out_mode, out_done, out_scale, out_name, out_description };

static int handles(struct view *v, const char *key)
{
	int yes;
	if (!v || v->over < 0)
		return 0;
	lua_rawgeti(L, LUA_REGISTRYINDEX, v->items);
	lua_rawgeti(L, -1, v->over + 1);
	raw(-1, key);
	yes = !lua_isnil(L, -1);
	lua_pop(L, 3);
	return yes;
}

static void act(const char *key, int value)
{
	struct view *v = under;
	int last;
	if (!handles(v, key))
		return;
	last = v == pop && !strcmp(key, "click") && !handles(v, "keep");
	lua_rawgeti(L, LUA_REGISTRYINDEX, under->items);
	lua_rawgeti(L, -1, under->over + 1);
	raw(-1, key);
	if (lua_isfunction(L, -1)) {
		lua_pushinteger(L, value);
		lua_pushstring(L, under->out->name);
		call(2, 0);
	} else {
		if (lua_isstring(L, -1))
			spawn(lua_tostring(L, -1), -1);
		lua_pop(L, 1);
	}
	lua_pop(L, 2);
	if (last && pop == v)
		close_view(v);
	dirty = 1;
}

static void aim(wl_fixed_t x, wl_fixed_t y)
{
	px = wl_fixed_to_double(x);
	py = wl_fixed_to_double(y);
	if (under && under == pop && px == gx && py == gy)
		px = py = -1;
}

static void hover(void)
{
	int was = under ? under->over : -1;
	if (!under)
		return;
	under->over = hit(under);
	if (under->over != was)
		dirty = 1;
	if (cursor)
		wp_cursor_shape_device_v1_set_shape(cursor, entered, handles(under, "click") || handles(under, "panel") ? WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_POINTER :
						    WP_CURSOR_SHAPE_DEVICE_V1_SHAPE_DEFAULT);
}

static void enter(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s, wl_fixed_t x, wl_fixed_t y)
{
	(void)d, (void)p;
	for (under = views; under && under->surface != s; under = under->next)
		;
	aim(x, y);
	entered = serial;
	scrolled = 0;
	hover();
}

static void leave(void *d, struct wl_pointer *p, uint32_t serial, struct wl_surface *s)
{
	(void)d, (void)p, (void)serial, (void)s;
	under = NULL;
	dirty = 1;
}

static void motion(void *d, struct wl_pointer *p, uint32_t time, wl_fixed_t x, wl_fixed_t y)
{
	(void)d, (void)p, (void)time;
	aim(x, y);
	hover();
}

static void button(void *d, struct wl_pointer *p, uint32_t serial, uint32_t time, uint32_t which, uint32_t state)
{
	(void)d, (void)p, (void)time;
	if (state != WL_POINTER_BUTTON_STATE_PRESSED)
		return;
	if (which == BTN_LEFT && under && !under->panel && handles(under, "panel"))
		toggle(serial);
	else
		act("click", which == BTN_LEFT ? 1 : which == BTN_MIDDLE ? 2 : which == BTN_RIGHT ? 3 : 4);
}

static void axis(void *d, struct wl_pointer *p, uint32_t time, uint32_t which, wl_fixed_t value)
{
	(void)d, (void)p, (void)time;
	if (which != WL_POINTER_AXIS_VERTICAL_SCROLL)
		return;
	scrolled += wl_fixed_to_double(value);
	while (fabs(scrolled) >= 10) {
		int way = scrolled > 0 ? 1 : -1;
		scrolled -= 10 * way;
		if (fabs(scrolled) > 100)
			scrolled = 0;
		act("scroll", -way);
	}
}

static const struct wl_pointer_listener pointer_events = { .enter = enter, .leave = leave, .motion = motion, .button = button, .axis = axis };

static void abilities(void *d, struct wl_seat *seat, uint32_t can)
{
	(void)d;
	if ((can & WL_SEAT_CAPABILITY_POINTER) && !pointer) {
		pointer = wl_seat_get_pointer(seat);
		wl_pointer_add_listener(pointer, &pointer_events, NULL);
		if (shapes)
			cursor = wp_cursor_shape_manager_v1_get_pointer(shapes, pointer);
	} else if (!(can & WL_SEAT_CAPABILITY_POINTER) && pointer) {
		if (cursor)
			wp_cursor_shape_device_v1_destroy(cursor);
		wl_pointer_destroy(pointer);
		pointer = NULL;
		cursor = NULL;
		under = NULL;
	}
}

static void seat_name(void *d, struct wl_seat *seat, const char *name)
{
	(void)d, (void)seat, (void)name;
}

static const struct wl_seat_listener seat_events = { abilities, seat_name };
static void ping(void *d, struct xdg_wm_base *b, uint32_t serial)
{
	(void)d;
	xdg_wm_base_pong(b, serial);
}

static const struct xdg_wm_base_listener base_events = { ping };

static void global(void *d, struct wl_registry *r, uint32_t id, const char *what, uint32_t version)
{
	(void)d;
	if (!strcmp(what, wl_compositor_interface.name) && version >= 4)
		compositor = wl_registry_bind(r, id, &wl_compositor_interface, 4);
	else if (!strcmp(what, wl_shm_interface.name))
		shm = wl_registry_bind(r, id, &wl_shm_interface, 1);
	else if (!strcmp(what, zwlr_layer_shell_v1_interface.name))
		shell = wl_registry_bind(r, id, &zwlr_layer_shell_v1_interface, 1);
	else if (!strcmp(what, xdg_wm_base_interface.name)) {
		base = wl_registry_bind(r, id, &xdg_wm_base_interface, version < 3 ? version : 3);
		xdg_wm_base_add_listener(base, &base_events, NULL);
	} else if (!strcmp(what, wp_cursor_shape_manager_v1_interface.name))
		shapes = wl_registry_bind(r, id, &wp_cursor_shape_manager_v1_interface, 1);
	else if (!strcmp(what, wl_seat_interface.name) && !seat)
		seat = wl_registry_bind(r, id, &wl_seat_interface, version < 2 ? version : 2);
	else if (!strcmp(what, wl_output_interface.name) && version >= 4) {
		struct out *o = calloc(1, sizeof *o);
		if (!o)
			return;
		o->id = id;
		o->scale = 1;
		o->wl = wl_registry_bind(r, id, &wl_output_interface, 4);
		wl_output_add_listener(o->wl, &out_events, o);
		o->next = outs;
		outs = o;
	}
}

static void gone(void *d, struct wl_registry *r, uint32_t id)
{
	struct out **p, *o;
	struct view *v, *next;
	(void)d, (void)r;
	for (p = &outs; *p && (*p)->id != id; p = &(*p)->next)
		;
	if (!(o = *p))
		return;
	if (pop && pop->out == o)
		close_view(pop);
	for (v = views; v; v = next) {
		next = v->next;
		if (v->out == o)
			close_view(v);
	}
	*p = o->next;
	wl_output_release(o->wl);
	free(o);
}

static const struct wl_registry_listener registry_events = { global, gone };

static void deliver(int ref, const char *s, size_t n)
{
	lua_rawgeti(L, LUA_REGISTRYINDEX, ref);
	lua_pushlstring(L, s, n);
	call(1, 0);
}

static void receive(struct feed *f)
{
	unsigned serial = f->serial;
	char *end;
	ssize_t n;
	if (f->size - f->len < 4096) {
		char *more = f->size < (1 << 22) ? realloc(f->buf, f->size + 16384) : NULL;
		if (!more) {
			warn("a command wrote too much, stopped");
			drop(f, 1);
			return;
		}
		f->buf = more;
		f->size += 16384;
	}
	n = read(f->fd, f->buf + f->len, f->size - f->len);
	if (n < 0 && (errno == EAGAIN || errno == EINTR))
		return;
	if (n > 0)
		f->len += n;
	if (f->lines == 2 && n > 0) {
		deliver(f->ref, f->buf, f->len);
		if (f->serial == serial)
			f->len = 0;
		return;
	}
	while (f->lines == 1 && (end = memchr(f->buf, '\n', f->len))) {
		size_t k = end - f->buf;
		deliver(f->ref, f->buf, k);
		if (f->serial != serial)
			return;
		memmove(f->buf, end + 1, f->len - k - 1);
		f->len -= k + 1;
	}
	if (n <= 0) {
		if (!f->lines || (f->lines == 1 && f->len))
			deliver(f->ref, f->buf, f->len);
		drop(f, 0);
	}
}

static void tick(void)
{
	long long t = clock_of(CLOCK_MONOTONIC);
	struct later **p = &laters, *due = NULL, *l;
	struct view *v;
	int i;
	for (i = 0; i < FEEDS; i++)
		if (feeds[i].fd >= 0 && feeds[i].due && feeds[i].due <= t) {
			warn("a command took more than 30 seconds, stopped");
			drop(&feeds[i], 1);
		}
	while ((l = *p))
		if (l->due <= t) {
			*p = l->next;
			l->next = due;
			due = l;
		} else
			p = &l->next;
	while ((l = due)) {
		due = l->next;
		lua_rawgeti(L, LUA_REGISTRYINDEX, l->ref);
		luaL_unref(L, LUA_REGISTRYINDEX, l->ref);
		free(l);
		call(0, 0);
	}
	t = clock_of(CLOCK_REALTIME);
	for (v = views; v; v = v->next)
		if (v->due && v->due <= t)
			update(v);
}

static void set(int fd, long long due, int flags)
{
	struct itimerspec t = { 0 };
	t.it_value.tv_sec = due / 1000;
	t.it_value.tv_nsec = due % 1000 * 1000000;
	timerfd_settime(fd, TFD_TIMER_ABSTIME | flags, &t, NULL);
}

static void arm(int wall, int steady)
{
	long long due = 0;
	struct later *l;
	struct view *v;
	int i;
	for (v = views; v; v = v->next)
		if (v->due && (!due || v->due < due))
			due = v->due;
	set(wall, due, TFD_TIMER_CANCEL_ON_SET);
	due = 0;
	for (l = laters; l; l = l->next)
		if (!due || l->due < due)
			due = l->due;
	for (i = 0; i < FEEDS; i++)
		if (feeds[i].fd >= 0 && feeds[i].due && (!due || feeds[i].due < due))
			due = feeds[i].due;
	set(steady, due, 0);
}

int main(int argc, char **argv)
{
	struct pollfd p[4 + FEEDS];
	struct wl_registry *registry;
	cairo_surface_t *blank;
	struct view *v;
	int notes, wall, steady, i, opt;
	uint64_t fired;
	while ((opt = getopt(argc, argv, "c:")) != -1)
		if (opt == 'c')
			asked = optarg;
		else
			return 2;
	if (optind < argc) {
		fprintf(stderr, "usage: mitre [-c settings.lua]\n");
		return 2;
	}
	setlocale(LC_CTYPE, "");
	setlocale(LC_TIME, "");
	signal(SIGCHLD, SIG_IGN);
	signal(SIGPIPE, SIG_IGN);
	for (i = 0; i < FEEDS; i++)
		feeds[i].fd = -1;
	if (!(display = wl_display_connect(NULL))) {
		fprintf(stderr, "mitre: no Wayland desktop here\n");
		return 1;
	}
	registry = wl_display_get_registry(display);
	wl_registry_add_listener(registry, &registry_events, NULL);
	wl_display_roundtrip(display);
	if (!compositor || !shm || !shell) {
		fprintf(stderr, "mitre: this desktop does not take bars (no layer-shell)\n");
		return 1;
	}
	if (seat)
		wl_seat_add_listener(seat, &seat_events, NULL);
	wl_display_roundtrip(display);
	blank = cairo_image_surface_create(CAIRO_FORMAT_ARGB32, 1, 1);
	scratch = cairo_create(blank);
	notes = inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
	wall = timerfd_create(CLOCK_REALTIME, TFD_NONBLOCK | TFD_CLOEXEC);
	steady = timerfd_create(CLOCK_MONOTONIC, TFD_NONBLOCK | TFD_CLOEXEC);
	start();
	look(notes);
	for (;;) {
		int map[FEEDS], n = 4, full;
		unsigned serial[FEEDS];
		if (dirty)
			for (v = views; v; v = v->next)
				update(v);
		dirty = 0;
		arm(wall, steady);
		while (wl_display_prepare_read(display) != 0)
			if (wl_display_dispatch_pending(display) < 0)
				goto end;
		full = wl_display_flush(display) < 0 && errno == EAGAIN;
		if (dirty) {
			wl_display_cancel_read(display);
			continue;
		}
		p[0] = (struct pollfd){ wl_display_get_fd(display), POLLIN | (full ? POLLOUT : 0), 0 };
		p[1] = (struct pollfd){ notes, POLLIN, 0 };
		p[2] = (struct pollfd){ wall, POLLIN, 0 };
		p[3] = (struct pollfd){ steady, POLLIN, 0 };
		for (i = 0; i < FEEDS; i++)
			if (feeds[i].fd >= 0) {
				map[n - 4] = i;
				serial[n - 4] = feeds[i].serial;
				p[n++] = (struct pollfd){ feeds[i].fd, POLLIN, 0 };
			}
		if (poll(p, n, -1) < 0) {
			wl_display_cancel_read(display);
			if (errno == EINTR)
				continue;
			break;
		}
		if (p[0].revents & ~POLLOUT)
			wl_display_read_events(display);
		else
			wl_display_cancel_read(display);
		if (wl_display_dispatch_pending(display) < 0 || (p[0].revents & (POLLHUP | POLLERR)))
			break;
		for (i = 4; i < n; i++)
			if (p[i].revents && feeds[map[i - 4]].serial == serial[i - 4])
				receive(&feeds[map[i - 4]]);
		if (p[2].revents && read(wall, &fired, sizeof fired) < 0 && errno == ECANCELED)
			dirty = 1;
		if (p[3].revents && read(steady, &fired, sizeof fired) < 0)
			dirty |= errno != EAGAIN;
		if (p[2].revents || p[3].revents)
			tick();
		if (p[1].revents && changed(notes)) {
			look(notes);
			start();
			look(notes);
		}
	}
end:
	stop();
	return 0;
}
