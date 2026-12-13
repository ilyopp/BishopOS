#include <errno.h>
#include <grp.h>
#include <pwd.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include <sys/stat.h>
#include <sys/sysmacros.h>

static const char *kind(mode_t m)
{
	return S_ISREG(m) ? "regular file" : S_ISDIR(m) ? "directory" : S_ISLNK(m) ? "symbolic link" :
	       S_ISCHR(m) ? "character special file" : S_ISBLK(m) ? "block special file" : S_ISFIFO(m) ? "fifo" :
	       S_ISSOCK(m) ? "socket" : "unknown";
}

static void perms(mode_t m, char *s)
{
	static const char rwx[] = "rwxrwxrwx";
	int i;
	s[0] = S_ISDIR(m) ? 'd' : S_ISLNK(m) ? 'l' : S_ISCHR(m) ? 'c' : S_ISBLK(m) ? 'b' : S_ISFIFO(m) ? 'p' : S_ISSOCK(m) ? 's' : '-';
	for (i = 0; i < 9; i++)
		s[i + 1] = m & (0400 >> i) ? rwx[i] : '-';
	if (m & S_ISUID)
		s[3] = m & 0100 ? 's' : 'S';
	if (m & S_ISGID)
		s[6] = m & 010 ? 's' : 'S';
	if (m & S_ISVTX)
		s[9] = m & 01 ? 't' : 'T';
	s[10] = 0;
}

static void when(time_t sec, long nsec, char *out, size_t n)
{
	struct tm tm;
	char a[64], z[16];
	localtime_r(&sec, &tm);
	strftime(a, sizeof a, "%Y-%m-%d %H:%M:%S", &tm);
	strftime(z, sizeof z, "%z", &tm);
	snprintf(out, n, "%s.%09ld %s", a, nsec, z);
}

static const char *user(uid_t u)
{
	struct passwd *p = getpwuid(u);
	return p ? p->pw_name : "UNKNOWN";
}

static const char *group(gid_t g)
{
	struct group *p = getgrgid(g);
	return p ? p->gr_name : "UNKNOWN";
}

static void format(const char *f, const char *name, const struct stat *st)
{
	char buf[64];
	for (; *f; f++) {
		if (*f == '\\' && f[1] == 'n') {
			putchar('\n');
			f++;
			continue;
		}
		if (*f == '\\' && f[1] == 't') {
			putchar('\t');
			f++;
			continue;
		}
		if (*f != '%' || !f[1]) {
			putchar(*f);
			continue;
		}
		switch (*++f) {
		case 'n': fputs(name, stdout); break;
		case 's': printf("%lld", (long long)st->st_size); break;
		case 'a': printf("%o", (unsigned)(st->st_mode & 07777)); break;
		case 'A': perms(st->st_mode, buf); fputs(buf, stdout); break;
		case 'u': printf("%u", (unsigned)st->st_uid); break;
		case 'g': printf("%u", (unsigned)st->st_gid); break;
		case 'U': fputs(user(st->st_uid), stdout); break;
		case 'G': fputs(group(st->st_gid), stdout); break;
		case 'i': printf("%llu", (unsigned long long)st->st_ino); break;
		case 'h': printf("%lu", (unsigned long)st->st_nlink); break;
		case 'b': printf("%lld", (long long)st->st_blocks); break;
		case 'B': fputs("512", stdout); break;
		case 'F': fputs(kind(st->st_mode), stdout); break;
		case 'f': printf("%x", (unsigned)st->st_mode); break;
		case 'd': printf("%llu", (unsigned long long)st->st_dev); break;
		case 't': printf("%x", major(st->st_rdev)); break;
		case 'T': printf("%x", minor(st->st_rdev)); break;
		case 'X': printf("%lld", (long long)st->st_atime); break;
		case 'Y': printf("%lld", (long long)st->st_mtime); break;
		case 'Z': printf("%lld", (long long)st->st_ctime); break;
		case 'x': when(st->st_atime, st->st_atime_nsec, buf, sizeof buf); fputs(buf, stdout); break;
		case 'y': when(st->st_mtime, st->st_mtime_nsec, buf, sizeof buf); fputs(buf, stdout); break;
		case 'z': when(st->st_ctime, st->st_ctime_nsec, buf, sizeof buf); fputs(buf, stdout); break;
		case '%': putchar('%'); break;
		default: putchar('%'); putchar(*f);
		}
	}
	putchar('\n');
}

int main(int argc, char **argv)
{
	const char *fmt = NULL;
	struct stat st;
	char p[12], a[64], m[64], c[64], link[4096];
	int ch, follow = 0, status = 0;
	while ((ch = getopt(argc, argv, "Lc:")) != -1)
		switch (ch) {
		case 'L': follow = 1; break;
		case 'c': fmt = optarg; break;
		default:
			fprintf(stderr, "usage: stat [-L] [-c FORMAT] FILE...\n");
			return 2;
		}
	if (optind == argc) {
		fprintf(stderr, "usage: stat [-L] [-c FORMAT] FILE...\n");
		return 2;
	}
	for (; optind < argc; optind++) {
		const char *f = argv[optind];
		if ((follow ? stat(f, &st) : lstat(f, &st)) < 0) {
			fprintf(stderr, "stat: %s: %s\n", f, strerror(errno));
			status = 1;
			continue;
		}
		if (fmt) {
			format(fmt, f, &st);
			continue;
		}
		ssize_t n = S_ISLNK(st.st_mode) ? readlink(f, link, sizeof link - 1) : -1;
		if (n >= 0)
			link[n] = 0;
		printf("  File: %s%s%s\n", f, n >= 0 ? " -> " : "", n >= 0 ? link : "");
		printf("  Size: %-15lld Blocks: %-10lld IO Block: %-6ld %s\n", (long long)st.st_size, (long long)st.st_blocks,
		       (long)st.st_blksize, kind(st.st_mode));
		printf("Device: %x,%x\tInode: %-11llu Links: %lu", major(st.st_dev), minor(st.st_dev),
		       (unsigned long long)st.st_ino, (unsigned long)st.st_nlink);
		if (S_ISCHR(st.st_mode) || S_ISBLK(st.st_mode))
			printf("\tDevice type: %x,%x", major(st.st_rdev), minor(st.st_rdev));
		perms(st.st_mode, p);
		when(st.st_atime, st.st_atime_nsec, a, sizeof a);
		when(st.st_mtime, st.st_mtime_nsec, m, sizeof m);
		when(st.st_ctime, st.st_ctime_nsec, c, sizeof c);
		printf("\nAccess: (%04o/%s)  Uid: (%5u/%8s)   Gid: (%5u/%8s)\n", (unsigned)(st.st_mode & 07777), p,
		       (unsigned)st.st_uid, user(st.st_uid), (unsigned)st.st_gid, group(st.st_gid));
		printf("Access: %s\nModify: %s\nChange: %s\n", a, m, c);
	}
	return status;
}
