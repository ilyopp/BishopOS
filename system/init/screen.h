#include <fcntl.h>
#include <string.h>
#include <sys/ioctl.h>
#include <unistd.h>

struct screen {
	int fd;
	long w, h, line;
	unsigned int var[40];
};

struct picture {
	long w, h;
	unsigned char px[1920 * 1080];
};

static int screen_open(struct screen *s)
{
	unsigned char fix[80];
	unsigned int ll;
	if ((s->fd = open("/dev/fb0", O_RDWR | O_CLOEXEC)) < 0)
		return -1;
	if (ioctl(s->fd, 0x4600, s->var) == 0 && ioctl(s->fd, 0x4602, fix) == 0 && s->var[6] == 32 && s->var[0] <= 8192 &&
	    s->var[0] && s->var[1] && s->var[1] <= 8192) {
		s->w = s->var[0];
		s->h = s->var[1];
		memcpy(&ll, fix + 48, 4);
		s->line = ll;
		if (s->line >= 4 * s->w)
			return 0;
	}
	close(s->fd);
	return -1;
}

static void screen_show(struct screen *s)
{
	s->var[4] = s->var[5] = 0;
	s->var[21] = 128;
	ioctl(s->fd, 0x4601, s->var);
}

static int plain;

static unsigned int shade(const struct screen *s, long g)
{
	long b = plain ? g : g * 274 >> 8;
	return (unsigned int)(plain ? g : g * 246 >> 8) << s->var[8] | (unsigned int)g << s->var[11] | (unsigned int)(b > 255 ? 255 : b) << s->var[14];
}

static int picture_read(struct picture *im, const char *path)
{
	unsigned char head[4];
	long n = 0, r, size;
	int fd = open(path, O_RDONLY | O_CLOEXEC);
	if (fd < 0)
		return -1;
	if (read(fd, head, 4) == 4) {
		im->w = head[0] | head[1] << 8;
		im->h = head[2] | head[3] << 8;
		size = im->w * im->h;
		if (im->w >= 2 && im->h >= 2 && size <= (long)sizeof im->px) {
			while (n < size && (r = read(fd, im->px + n, size - n)) > 0)
				n += r;
			if (n == size) {
				close(fd);
				return 0;
			}
		}
	}
	im->w = im->h = 0;
	close(fd);
	return -1;
}

static void picture_line(const struct picture *im, const struct screen *s, long y, unsigned int *out)
{
	long step = (im->w << 16) / s->w, x, x0, sy, py, fy, d;
	if ((im->h << 16) / s->h < step)
		step = (im->h << 16) / s->h;
	x0 = ((im->w << 16) - step * s->w) / 2;
	sy = ((im->h << 16) - step * s->h) / 2 + step * y;
	py = sy >> 16;
	fy = sy >> 8 & 255;
	d = py + 1 < im->h ? im->w : 0;
	for (x = 0; x < s->w; x++) {
		long sx = x0 + step * x, a = sx >> 16, fx = sx >> 8 & 255, k = a + 1 < im->w;
		const unsigned char *p = im->px + py * im->w + a;
		out[x] = shade(s, ((p[0] * (256 - fx) + p[k] * fx) * (256 - fy) + (p[d] * (256 - fx) + p[d + k] * fx) * fy) >> 16);
	}
}
