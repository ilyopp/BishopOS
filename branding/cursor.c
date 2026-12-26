#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define FRAMES 24
#define EDGE 1.15

enum { ARROW, HAND, OPEN, FIST, TEXT, CROSS, MOVE, ACROSS, COLUMN, NO, WAIT, BUSY, HELP, COPY, NODROP, ZOOMIN, ZOOMOUT };

static const struct cursor {
	const char *name, *also;
	int shape, turn, x, y;
} cursors[] = {
	{ "default", "left_ptr arrow top_left_arrow context-menu alias dnd-link link", ARROW, 0, 5, 3 },
	{ "pointer", "hand hand1 hand2 pointing_hand", HAND, 0, 9, 3 },
	{ "grab", "openhand", OPEN, 0, 12, 12 },
	{ "grabbing", "closedhand dnd-move dnd-none", FIST, 0, 12, 12 },
	{ "text", "xterm ibeam", TEXT, 0, 12, 12 },
	{ "vertical-text", "", TEXT, 90, 12, 12 },
	{ "crosshair", "cross tcross cell", CROSS, 0, 12, 12 },
	{ "move", "fleur all-scroll size_all", MOVE, 0, 12, 12 },
	{ "ew-resize", "e-resize w-resize left_side right_side size_hor", ACROSS, 0, 12, 12 },
	{ "ns-resize", "n-resize s-resize top_side bottom_side size_ver", ACROSS, 90, 12, 12 },
	{ "nwse-resize", "nw-resize se-resize top_left_corner bottom_right_corner size_fdiag", ACROSS, 45, 12, 12 },
	{ "nesw-resize", "ne-resize sw-resize top_right_corner bottom_left_corner size_bdiag", ACROSS, -45, 12, 12 },
	{ "col-resize", "sb_h_double_arrow split_h", COLUMN, 0, 12, 12 },
	{ "row-resize", "sb_v_double_arrow split_v", COLUMN, 90, 12, 12 },
	{ "not-allowed", "crossed_circle forbidden", NO, 0, 12, 12 },
	{ "no-drop", "dnd-no-drop", NODROP, 0, 5, 3 },
	{ "wait", "watch", WAIT, 0, 12, 12 },
	{ "progress", "left_ptr_watch half-busy", BUSY, 0, 5, 3 },
	{ "help", "question_arrow whats_this", HELP, 0, 5, 3 },
	{ "copy", "dnd-copy", COPY, 0, 5, 3 },
	{ "zoom-in", "", ZOOMIN, 0, 10, 10 },
	{ "zoom-out", "", ZOOMOUT, 0, 10, 10 },
};

static double stick(double x, double y, double ax, double ay, double bx, double by, double r)
{
	double dx = bx - ax, dy = by - ay, l = dx * dx + dy * dy, t = l ? ((x - ax) * dx + (y - ay) * dy) / l : 0;
	t = t < 0 ? 0 : t > 1 ? 1 : t;
	return hypot(x - ax - t * dx, y - ay - t * dy) - r;
}

static double poly(double x, double y, const double (*p)[2], int n, double r)
{
	double d = 1e9;
	int i, j, in = 0;
	for (i = 0, j = n - 1; i < n; j = i++) {
		d = fmin(d, stick(x, y, p[j][0], p[j][1], p[i][0], p[i][1], 0));
		if ((p[i][1] > y) != (p[j][1] > y) && x < (p[j][0] - p[i][0]) * (y - p[i][1]) / (p[j][1] - p[i][1]) + p[i][0])
			in = !in;
	}
	return (in ? -d : d) - r;
}

static double ring(double x, double y, double cx, double cy, double r, double w)
{
	return fabs(hypot(x - cx, y - cy) - r) - w;
}

static double arc(double x, double y, double cx, double cy, double r, double w, double from)
{
	double a = fmod(atan2(y - cy, x - cx) - from + 4 * M_PI, 2 * M_PI), span = 1.7;
	if (a < span)
		return ring(x, y, cx, cy, r, w);
	return fmin(hypot(x - cx - r * cos(from), y - cy - r * sin(from)), hypot(x - cx - r * cos(from + span), y - cy - r * sin(from + span))) - w;
}

static double arrow(double x, double y)
{
	static const double p[][2] = { { 5.6, 3.8 }, { 5.6, 17.6 }, { 9.4, 14.1 }, { 14.9, 13.7 } };
	return poly(x, y, p, 4, 1);
}

static double heads(double x, double y)
{
	static const double p[][2] = { { 20.6, 12 }, { 17.2, 9 }, { 17.2, 15 } };
	return fmin(stick(x, y, 5, 12, 19, 12, 0.8), poly(12 + fabs(x - 12), y, p, 3, 0.6));
}

static double fingers(double x, double y, const double (*f)[4], double *line)
{
	static const double palm[][2] = { { 8.8, 13 }, { 18.6, 13 }, { 18.2, 17.4 }, { 16.6, 19.8 }, { 11, 19.8 } };
	double d = poly(x, y, palm, 5, 1);
	int i;
	for (i = 0; i < 4; i++)
		d = fmin(d, stick(x, y, f[i][0], f[i][1], f[i][0], 14, f[i][2]));
	for (i = 0; i < 3; i++)
		*line = fmin(*line, stick(x, y, f[i][3], fmax(f[i][1], f[i + 1][1]) + 0.6, f[i][3], 13.4, 0.28));
	return d;
}

static double shape(int kind, double x, double y, double turn, double *line)
{
	static const double hand[][4] = { { 9.4, 4.6, 1.6, 11 }, { 12.6, 10, 1.6, 14.2 }, { 15.7, 10.6, 1.5, 17.2 }, { 18.5, 11.6, 1.3, 0 } };
	static const double open[][4] = { { 9, 6.2, 1.5, 10.6 }, { 12.1, 4.8, 1.5, 13.7 }, { 15.2, 5.6, 1.5, 16.8 }, { 18.2, 8, 1.4, 0 } };
	static const double fist[][4] = { { 9, 10.4, 1.5, 10.6 }, { 12.1, 9.8, 1.5, 13.7 }, { 15.2, 10, 1.5, 16.8 }, { 18.2, 11, 1.4, 0 } };
	double d;
	switch (kind) {
	case HAND: return fmin(fingers(x, y, hand, line), stick(x, y, 5.6, 13.4, 10, 18, 1.5));
	case OPEN: return fmin(fingers(x, y, open, line), stick(x, y, 5.2, 12.6, 10, 18, 1.5));
	case FIST: return fmin(fingers(x, y, fist, line), stick(x, y, 6.8, 13.6, 10, 17.4, 1.5));
	case TEXT:
		d = stick(x, y, 12, 5, 12, 19, 0.7);
		d = fmin(d, stick(x, y, 9.6, 4.4, 14.4, 4.4, 0.7));
		return fmin(d, stick(x, y, 9.6, 19.6, 14.4, 19.6, 0.7));
	case CROSS: return fmin(stick(x, y, 12, 4, 12, 20, 0.6), stick(x, y, 4, 12, 20, 12, 0.6));
	case MOVE: return fmin(heads(x, y), heads(y, x));
	case ACROSS: return heads(x, y);
	case COLUMN: return fmin(heads(x, y), stick(x, y, 12, 6, 12, 18, 0.8));
	case NO: return fmin(ring(x, y, 12, 12, 7.4, 1.2), stick(x, y, 6.9, 6.9, 17.1, 17.1, 1.1));
	case WAIT:
		*line = arc(x, y, 12, 12, 7.4, 0.9, turn);
		return ring(x, y, 12, 12, 7.4, 1.7);
	case BUSY:
		*line = arc(x, y, 17.4, 18, 3.3, 0.6, turn);
		return fmin(arrow(x, y), ring(x, y, 17.4, 18, 3.3, 1.2));
	case HELP:
		d = fmin(arrow(x, y), arc(x, y, 18, 15.2, 2, 0.75, -M_PI));
		d = fmin(d, fmin(stick(x, y, 20, 15.2, 18.1, 17.7, 0.75), stick(x, y, 18, 15.2 - 2, 20, 15.2, 0.75)));
		return fmin(d, stick(x, y, 18, 20.9, 18, 21, 0.85));
	case COPY: return fmin(arrow(x, y), fmin(stick(x, y, 15.2, 18.6, 21, 18.6, 0.8), stick(x, y, 18.1, 15.7, 18.1, 21.5, 0.8)));
	case NODROP: return fmin(arrow(x, y), fmin(ring(x, y, 17.8, 18.2, 3.3, 0.8), stick(x, y, 15.6, 16, 20, 20.4, 0.7)));
	case ZOOMIN:
	case ZOOMOUT:
		d = fmin(ring(x, y, 10, 10, 6, 1), stick(x, y, 14.8, 14.8, 20, 20, 1.3));
		d = fmin(d, stick(x, y, 7.6, 10, 12.4, 10, 0.7));
		return kind == ZOOMIN ? fmin(d, stick(x, y, 10, 7.6, 10, 12.4, 0.7)) : d;
	}
	return arrow(x, y);
}

static double cover(double d, double unit)
{
	d = 0.5 - d * unit;
	return d < 0 ? 0 : d > 1 ? 1 : d;
}

static void put(FILE *f, uint32_t v)
{
	unsigned char b[4] = { v, v >> 8, v >> 16, v >> 24 };
	fwrite(b, 1, 4, f);
}

static void draw(FILE *f, const struct cursor *c, int size, int frame)
{
	double unit = size / 24.0, a = c->turn * M_PI / 180, turn = 2 * M_PI * frame / FRAMES;
	int x, y;
	for (y = 0; y < size; y++)
		for (x = 0; x < size; x++) {
			double u = (x + 0.5) / unit - 12, v = (y + 0.5) / unit - 12, line = 1e9, d, all, in, over, tone;
			d = shape(c->shape, 12 + u * cos(a) + v * sin(a), 12 - u * sin(a) + v * cos(a), turn, &line);
			all = cover(d - EDGE, unit);
			in = cover(d, unit);
			over = cover(line, unit) * in;
			tone = 0xec * (1 - in) + 0x16 * in;
			tone = (tone * (1 - over) + 0xec * over) * all;
			put(f, (uint32_t)(all * 255 + 0.5) << 24 | (uint32_t)(tone + 0.5) * 0x010101);
		}
}

int main(int argc, char **argv)
{
	static const int sizes[] = { 24, 32, 48, 64, 96 };
	size_t i, s, n = sizeof sizes / sizeof *sizes;
	if (argc != 2 || chdir(argv[1]) < 0) {
		fprintf(stderr, "usage: cursor directory\n");
		return 1;
	}
	for (i = 0; i < sizeof cursors / sizeof *cursors; i++) {
		const struct cursor *c = &cursors[i];
		int k, frames = c->shape == WAIT || c->shape == BUSY ? FRAMES : 1;
		uint32_t at = 16 + 12 * n * frames;
		char also[256], *name;
		FILE *f = fopen(c->name, "wb");
		if (!f)
			return 1;
		fwrite("Xcur", 1, 4, f);
		put(f, 16);
		put(f, 0x10000);
		put(f, n * frames);
		for (s = 0; s < n; s++)
			for (k = 0; k < frames; k++) {
				put(f, 0xfffd0002);
				put(f, sizes[s]);
				put(f, at);
				at += 36 + 4 * sizes[s] * sizes[s];
			}
		for (s = 0; s < n; s++)
			for (k = 0; k < frames; k++) {
				put(f, 36);
				put(f, 0xfffd0002);
				put(f, sizes[s]);
				put(f, 1);
				put(f, sizes[s]);
				put(f, sizes[s]);
				put(f, c->x * sizes[s] / 24);
				put(f, c->y * sizes[s] / 24);
				put(f, frames > 1 ? 40 : 0);
				draw(f, c, sizes[s], k);
			}
		if (fclose(f))
			return 1;
		snprintf(also, sizeof also, "%s", c->also);
		for (name = strtok(also, " "); name; name = strtok(NULL, " "))
			if (symlink(c->name, name) < 0)
				return 1;
	}
	return 0;
}
