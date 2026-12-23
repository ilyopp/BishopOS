#include <fcntl.h>
#include <math.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define UI_POINTS 1024

struct canvas {
	unsigned int *px;
	long w, h, from, to;
};

struct font {
	unsigned char *d;
	long size, glyf, loca, cmap, hmtx, wide, longs;
	float em;
};

static struct {
	float x[UI_POINTS], y[UI_POINTS];
	unsigned char on[UI_POINTS], end[UI_POINTS];
	int n;
} ui_shape;

static long ui_u8(const struct font *f, long o)
{
	return o >= 0 && o < f->size ? f->d[o] : 0;
}

static long ui_u16(const struct font *f, long o)
{
	return ui_u8(f, o) << 8 | ui_u8(f, o + 1);
}

static long ui_s16(const struct font *f, long o)
{
	return (short)ui_u16(f, o);
}

static long ui_u32(const struct font *f, long o)
{
	return ui_u16(f, o) << 16 | ui_u16(f, o + 2);
}

static int font_open(struct font *f, const char *path)
{
	struct stat st;
	long n = 0, r, i, map = 0;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	memset(f, 0, sizeof *f);
	if (fd < 0)
		return -1;
	if (fstat(fd, &st) == 0 && st.st_size > 12 && st.st_size < 16 << 20 && (f->d = malloc(st.st_size))) {
		while (n < st.st_size && (r = read(fd, f->d + n, st.st_size - n)) > 0)
			n += r;
		f->size = n;
	}
	close(fd);
	for (i = 0; i < ui_u16(f, 4); i++) {
		long t = 12 + 16 * i, tag = ui_u32(f, t), at = ui_u32(f, t + 8);
		if (tag == 0x68656164) {
			f->em = ui_u16(f, at + 18);
			f->longs = ui_u16(f, at + 50);
		} else if (tag == 0x68686561)
			f->wide = ui_u16(f, at + 34);
		else if (tag == 0x676c7966)
			f->glyf = at;
		else if (tag == 0x6c6f6361)
			f->loca = at;
		else if (tag == 0x686d7478)
			f->hmtx = at;
		else if (tag == 0x636d6170)
			map = at;
	}
	for (i = 0; map && i < ui_u16(f, map + 2); i++) {
		long at = map + ui_u32(f, map + 4 + 8 * i + 4);
		if (ui_u16(f, at) == 4)
			f->cmap = at;
	}
	if (f->em >= 16 && f->wide && f->glyf && f->loca && f->hmtx && f->cmap)
		return 0;
	free(f->d);
	memset(f, 0, sizeof *f);
	return -1;
}

static long ui_glyph(const struct font *f, long c)
{
	long n = ui_u16(f, f->cmap + 6), i, a = f->cmap + 14;
	for (i = 0; i < n; i += 2)
		if (ui_u16(f, a + i) >= c) {
			long first = ui_u16(f, a + n + 2 + i), delta = ui_u16(f, a + 2 * n + 2 + i), at = a + 3 * n + 2 + i, r = ui_u16(f, at), g;
			if (first > c)
				return 0;
			if (!r)
				return (c + delta) & 0xffff;
			g = ui_u16(f, at + r + 2 * (c - first));
			return g ? (g + delta) & 0xffff : 0;
		}
	return 0;
}

static void ui_outline(const struct font *f, long g, float sx, float sy, float dx, float dy, int depth)
{
	long o = f->longs ? ui_u32(f, f->loca + 4 * g) : 2 * ui_u16(f, f->loca + 2 * g);
	long e = f->longs ? ui_u32(f, f->loca + 4 * g + 4) : 2 * ui_u16(f, f->loca + 2 * g + 2);
	long n, p, i, np, from = ui_shape.n, v, k;
	if (e <= o || depth > 4)
		return;
	o += f->glyf;
	n = ui_s16(f, o);
	p = o + 10;
	if (n < 0) {
		do {
			float a = 1, b = 1, x = 0, y = 0;
			long part;
			v = ui_u16(f, p);
			part = ui_u16(f, p + 2);
			p += 4;
			if (v & 2) {
				x = v & 1 ? ui_s16(f, p) : (signed char)ui_u8(f, p);
				y = v & 1 ? ui_s16(f, p + 2) : (signed char)ui_u8(f, p + 1);
			}
			p += v & 1 ? 4 : 2;
			if (v & 8) {
				a = b = ui_s16(f, p) / 16384.0f;
				p += 2;
			} else if (v & 0x40) {
				a = ui_s16(f, p) / 16384.0f;
				b = ui_s16(f, p + 2) / 16384.0f;
				p += 4;
			} else if (v & 0x80)
				p += 8;
			ui_outline(f, part, sx * a, sy * b, dx + x * sx, dy + y * sy, depth + 1);
		} while (v & 0x20 && p < f->size);
		return;
	}
	if (!n)
		return;
	np = ui_u16(f, p + 2 * n - 2) + 1;
	if (from + np > UI_POINTS)
		return;
	memset(ui_shape.end + from, 0, np);
	for (i = 0; i < n; i++)
		if ((v = ui_u16(f, p + 2 * i)) < np)
			ui_shape.end[from + v] = 1;
	p += 2 * n;
	p += 2 + ui_u16(f, p);
	for (i = 0; i < np;) {
		v = ui_u8(f, p++);
		k = v & 8 ? ui_u8(f, p++) : 0;
		do
			ui_shape.on[from + i++] = v;
		while (k-- && i < np);
	}
	for (i = v = 0; i < np; i++) {
		long b = ui_shape.on[from + i];
		if (b & 2)
			v += b & 16 ? ui_u8(f, p) : -ui_u8(f, p), p++;
		else if (!(b & 16))
			v += ui_s16(f, p), p += 2;
		ui_shape.x[from + i] = dx + v * sx;
	}
	for (i = v = 0; i < np; i++) {
		long b = ui_shape.on[from + i];
		if (b & 4)
			v += b & 32 ? ui_u8(f, p) : -ui_u8(f, p), p++;
		else if (!(b & 32))
			v += ui_s16(f, p), p += 2;
		ui_shape.y[from + i] = dy + v * sy;
		ui_shape.on[from + i] = b & 1;
	}
	ui_shape.n = from + np;
}

static void ui_blend(unsigned int *p, unsigned int ink, float cover)
{
	unsigned int a = cover <= 0 ? 0 : cover >= 1 ? 256 : (unsigned int)(cover * 256);
	unsigned int rb = ((*p & 0xff00ff) * (256 - a) + (ink & 0xff00ff) * a) >> 8 & 0xff00ff;
	*p = rb | (((*p >> 8 & 0xff00ff) * (256 - a) + (ink >> 8 & 0xff00ff) * a) & 0xff00ff00);
}

static void ui_edge(float *acc, long w, long h, float x0, float y0, float x1, float y1)
{
	float dir = 1, slope, x, t;
	long y;
	if (y0 == y1)
		return;
	if (y0 > y1) {
		dir = -1;
		t = x0, x0 = x1, x1 = t;
		t = y0, y0 = y1, y1 = t;
	}
	slope = (x1 - x0) / (y1 - y0);
	x = x0;
	for (y = (long)y0; y < h && y < y1; y++) {
		float dy = (y + 1 < y1 ? y + 1 : y1) - (y > y0 ? y : y0), next = x + slope * dy, d = dy * dir, *line = acc + y * w;
		float a = x < next ? x : next, b = x < next ? next : x, sum = 0, area;
		long i = (long)a, k;
		if (b - a < 1e-4f) {
			sum = i + 1 - a;
			line[i] += d * sum;
			k = i + 1;
		} else
			for (k = i; k < w && k < b; k++) {
				float l = a > k ? a : k, r = b < k + 1 ? b : k + 1;
				area = (r - l) / (b - a) * (k + 1 - (l + r) / 2) + (l - a) / (b - a);
				line[k] += d * (area - sum);
				sum = area;
			}
		if (k < w)
			line[k] += d * (1 - sum);
		x = next;
	}
}

static void ui_fill(struct canvas *c, unsigned int ink, float alpha)
{
	float x0 = 1e9f, y0 = 1e9f, x1 = -1e9f, y1 = -1e9f, *acc;
	long left, top, w, h, x, y;
	int i, j, first = 0;
	for (i = 0; i < ui_shape.n; i++) {
		x0 = ui_shape.x[i] < x0 ? ui_shape.x[i] : x0;
		x1 = ui_shape.x[i] > x1 ? ui_shape.x[i] : x1;
		y0 = ui_shape.y[i] < y0 ? ui_shape.y[i] : y0;
		y1 = ui_shape.y[i] > y1 ? ui_shape.y[i] : y1;
	}
	if (!ui_shape.n || y1 < c->from || y0 > c->to || x0 < -4096 || y0 < -4096 || x1 > 12288 || y1 > 12288 || x1 - x0 > 2048 || y1 - y0 > 2048)
		return;
	left = (long)x0 - 1;
	top = (long)y0 - 1;
	w = (long)x1 - left + 3;
	h = (long)y1 - top + 3;
	if (!(acc = calloc(w * h, sizeof *acc)))
		return;
	for (i = 0; i < ui_shape.n; i++) {
		float ax, ay, sx, sy;
		int n, last;
		if (!ui_shape.end[i])
			continue;
		n = i - first + 1;
		last = i;
		if (ui_shape.on[first]) {
			sx = ui_shape.x[first];
			sy = ui_shape.y[first];
		} else if (ui_shape.on[last]) {
			sx = ui_shape.x[last];
			sy = ui_shape.y[last];
		} else {
			sx = (ui_shape.x[first] + ui_shape.x[last]) / 2;
			sy = (ui_shape.y[first] + ui_shape.y[last]) / 2;
		}
		ax = sx;
		ay = sy;
		for (j = 0; j < n; j++) {
			int p = first + j, q = first + (j + 1) % n, k;
			float ex, ey, px = ax, py = ay;
			if (ui_shape.on[p]) {
				ui_edge(acc, w, h, ax - left, ay - top, ui_shape.x[p] - left, ui_shape.y[p] - top);
				ax = ui_shape.x[p];
				ay = ui_shape.y[p];
				continue;
			}
			ex = ui_shape.on[q] ? ui_shape.x[q] : (ui_shape.x[p] + ui_shape.x[q]) / 2;
			ey = ui_shape.on[q] ? ui_shape.y[q] : (ui_shape.y[p] + ui_shape.y[q]) / 2;
			for (k = 1; k <= 8; k++) {
				float t = k / 8.0f, u = 1 - t;
				float bx = u * u * px + 2 * u * t * ui_shape.x[p] + t * t * ex, by = u * u * py + 2 * u * t * ui_shape.y[p] + t * t * ey;
				ui_edge(acc, w, h, ax - left, ay - top, bx - left, by - top);
				ax = bx;
				ay = by;
			}
		}
		ui_edge(acc, w, h, ax - left, ay - top, sx - left, sy - top);
		first = i + 1;
	}
	for (y = 0; y < h; y++) {
		float sum = 0;
		for (x = 0; x < w; x++) {
			sum += acc[y * w + x];
			if (left + x >= 0 && left + x < c->w && top + y >= c->from && top + y < c->to)
				ui_blend(c->px + (top + y) * c->w + left + x, ink, (sum < 0 ? -sum : sum) * alpha);
		}
	}
	free(acc);
}

static float ui_text(struct canvas *c, const struct font *f, float size, float x, float y, const char *s, unsigned int ink, float alpha)
{
	const unsigned char *t = (const unsigned char *)s;
	float k = size / (f->em ? f->em : 1);
	while (*t) {
		long ch = *t++, more = ch >= 0xf0 ? 3 : ch >= 0xe0 ? 2 : ch >= 0xc0 ? 1 : 0, g;
		if (more)
			for (ch &= 0x3f >> more; more-- && (*t & 0xc0) == 0x80; t++)
				ch = ch << 6 | (*t & 0x3f);
		g = ui_glyph(f, ch);
		if (c) {
			ui_shape.n = 0;
			ui_outline(f, g, k, -k, x, y, 0);
			ui_fill(c, ink, alpha);
		}
		x += k * ui_u16(f, f->hmtx + 4 * (g < f->wide || !f->wide ? g : f->wide - 1));
	}
	return x;
}

static void ui_box(struct canvas *c, float x, float y, float w, float h, float r, float line, unsigned int ink, float alpha)
{
	long i, j, x0 = (long)x - 2, x1 = (long)(x + w) + 3, y0 = (long)y - 2, y1 = (long)(y + h) + 3;
	x0 = x0 < 0 ? 0 : x0;
	y0 = y0 < c->from ? c->from : y0;
	for (j = y0; j < y1 && j < c->to; j++)
		for (i = x0; i < x1 && i < c->w; i++) {
			float dx = fabsf(i + 0.5f - x - w / 2) - w / 2 + r, dy = fabsf(j + 0.5f - y - h / 2) - h / 2 + r, d;
			if (dx > 0 && dy > 0)
				d = sqrtf(dx * dx + dy * dy) - r;
			else
				d = (dx > dy ? dx : dy) - r;
			if (line > 0)
				d = fabsf(d) - line / 2;
			ui_blend(c->px + j * c->w + i, ink, (0.5f - d > 1 ? 1 : 0.5f - d) * alpha);
		}
}

static void ui_stroke(struct canvas *c, const float *p, int n, float width, unsigned int ink, float alpha)
{
	float x0 = 1e9f, y0 = 1e9f, x1 = 0, y1 = 0, d, best;
	long i, j;
	int k;
	for (k = 0; k < n; k++) {
		x0 = p[2 * k] < x0 ? p[2 * k] : x0;
		x1 = p[2 * k] > x1 ? p[2 * k] : x1;
		y0 = p[2 * k + 1] < y0 ? p[2 * k + 1] : y0;
		y1 = p[2 * k + 1] > y1 ? p[2 * k + 1] : y1;
	}
	x0 = x0 - width - 1 < 0 ? 0 : x0 - width - 1;
	y0 = y0 - width - 1 < c->from ? c->from : y0 - width - 1;
	for (j = (long)y0; j < c->to && j <= y1 + width + 1; j++)
		for (i = (long)x0; i < c->w && i <= x1 + width + 1; i++) {
			best = 1e9f;
			for (k = 0; k + 1 < n; k++) {
				const float *a = p + 2 * k;
				float bx = a[2] - a[0], by = a[3] - a[1], qx = i + 0.5f - a[0], qy = j + 0.5f - a[1], t = bx * bx + by * by;
				t = t > 0 ? (qx * bx + qy * by) / t : 0;
				t = t < 0 ? 0 : t > 1 ? 1 : t;
				qx -= t * bx;
				qy -= t * by;
				if ((d = qx * qx + qy * qy) < best)
					best = d;
			}
			d = 0.5f + width / 2 - sqrtf(best);
			ui_blend(c->px + j * c->w + i, ink, (d > 1 ? 1 : d) * alpha);
		}
}

static void ui_arc(struct canvas *c, float x, float y, float r, float from, float to, float width, unsigned int ink, float alpha)
{
	float p[34];
	int i;
	for (i = 0; i < 17; i++) {
		p[2 * i] = x + r * cosf(from + (to - from) * i / 16);
		p[2 * i + 1] = y + r * sinf(from + (to - from) * i / 16);
	}
	ui_stroke(c, p, 17, width, ink, alpha);
}
