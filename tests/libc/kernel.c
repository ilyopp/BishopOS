#include <errno.h>
#include <fcntl.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mount.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/wait.h>
#include <unistd.h>

static void check(const char *name, long r)
{
	printf("%-20s %s\n", name, r < 0 ? strerror(errno) : "ok");
}

static long closing(long fd)
{
	if (fd >= 0)
		close(fd);
	return fd;
}

static int child(int (*fn)(void))
{
	int st;
	pid_t pid = fork();
	if (!pid)
		_exit(fn());
	if (pid < 0 || waitpid(pid, &st, 0) < 0)
		return -1;
	return WIFEXITED(st) ? WEXITSTATUS(st) : 100;
}

static int map(const char *file, const char *line)
{
	int fd = open(file, O_WRONLY), ok;
	if (fd < 0)
		return -1;
	ok = write(fd, line, strlen(line)) == (ssize_t)strlen(line);
	close(fd);
	return ok ? 0 : -1;
}

static int in_namespaces(void)
{
	char dir[64], opts[256];
	static const char *const sub[] = { "lower", "upper", "work", "merged" };
	int i, fd;
	uid_t uid = getuid();
	gid_t gid = getgid();
	if (syscall(272, 0x10000000 | 0x00020000 | 0x04000000 | 0x08000000 | 0x40000000) < 0)
		return 1;
	if (map("/proc/self/setgroups", "deny") || (snprintf(opts, sizeof opts, "0 %d 1", (int)uid), map("/proc/self/uid_map", opts)) ||
	    (snprintf(opts, sizeof opts, "0 %d 1", (int)gid), map("/proc/self/gid_map", opts)))
		return 8;
	if (sethostname("inside", 6) < 0)
		return 2;
	snprintf(dir, sizeof dir, "/tmp/bishop-kernel-%d", (int)getppid());
	if (mkdir(dir, 0700) < 0 || mount("tmpfs", dir, "tmpfs", 0, NULL) < 0)
		return 3;
	for (i = 0; i < 4; i++) {
		snprintf(opts, sizeof opts, "%s/%s", dir, sub[i]);
		if (mkdir(opts, 0755) < 0)
			return 4;
	}
	snprintf(opts, sizeof opts, "%s/lower/file", dir);
	fd = open(opts, O_WRONLY | O_CREAT, 0644);
	if (fd < 0 || write(fd, "x", 1) != 1)
		return 5;
	close(fd);
	snprintf(opts, sizeof opts, "lowerdir=%s/lower,upperdir=%s/upper,workdir=%s/work", dir, dir, dir);
	{
		char merged[80];
		snprintf(merged, sizeof merged, "%s/merged", dir);
		if (mount("overlay", merged, "overlay", 0, opts) < 0)
			return 6;
		snprintf(opts, sizeof opts, "%s/merged/file", dir);
		if (access(opts, R_OK) < 0)
			return 7;
	}
	return 0;
}

static int pid_one(void)
{
	return getpid() == 1 ? 0 : 1;
}

static int in_pid_namespace(void)
{
	if (syscall(272, 0x10000000 | 0x20000000) < 0)
		return 1;
	return child(pid_one) ? 2 : 0;
}

static long int80_getpid(void)
{
	long r = 20;
	__asm__ volatile("int $0x80" : "+a"(r) : : "memory");
	return r;
}

int main(void)
{
	int futex_word = 0, fd, ns;
	unsigned long mask = 0;
	unsigned char uring[120], rseq_buf[96], *rseq_area = (unsigned char *)(((unsigned long)rseq_buf + 31) & ~31UL);
	long id, action = 0x7fff0000L, buf = 42, got = 0;
	struct {
		void *base;
		unsigned long len;
	} local = { &got, sizeof got }, remote = { &buf, sizeof buf };
	char fs[64];
	check("futex", syscall(202, &futex_word, 1, 1, 0, 0, 0));
	check("epoll", closing(syscall(291, 0)));
	check("eventfd", closing(syscall(290, 0, 0)));
	check("signalfd", closing(syscall(289, -1, &mask, 8, 0)));
	check("timerfd", closing(syscall(283, 1, 0)));
	check("inotify", closing(syscall(294, 0)));
	check("memfd", closing(syscall(319, "t", 0)));
	memset(uring, 0, sizeof uring);
	fd = syscall(425, 4, uring);
	if (fd < 0 && (errno == EPERM || errno == EACCES))
		fd = 0;
	check("io_uring", closing(fd));
	check("membarrier", syscall(324, 0, 0, 0));
	memset(rseq_area, 0, 32);
	id = syscall(334, rseq_area, 32, 0, 0x53053053);
	if (id < 0 && errno == EBUSY)
		id = 0;
	check("rseq", id);
	check("timer_create", syscall(222, 1, 0, &id));
	id = syscall(29, 0, 4096, 01600);
	check("sysv shm", id);
	if (id >= 0)
		syscall(31, id, 0, 0);
	fd = syscall(240, "bishop-kernel-test", O_CREAT | O_RDWR, 0600, 0);
	check("posix mqueue", closing(fd));
	syscall(241, "bishop-kernel-test");
	check("seccomp", syscall(317, 2, 0, &action));
	check("kcmp", syscall(312, getpid(), getpid(), 0, 0, 0));
	check("process_vm_readv", syscall(310, getpid(), &local, 1, &remote, 1, 0) == 8 && got == 42 ? 0 : -1);
	check("sysctl", closing(open("/proc/sys/kernel/ostype", O_RDONLY)));
	check("pty", closing(open("/dev/ptmx", O_RDWR | O_NOCTTY)));
	check("ia32 syscalls", int80_getpid() == getpid() ? 0 : -1);
	check("ipv6 socket", closing(socket(10, SOCK_DGRAM, 0)));
	check("nftables netlink", closing(socket(16, SOCK_RAW, 12)));
	ns = child(in_namespaces);
	snprintf(fs, sizeof fs, "/tmp/bishop-kernel-%d", (int)getpid());
	rmdir(fs);
	printf("%-20s %s (%d)\n", "user+mount ns", ns ? "failed" : "ok", ns);
	ns = child(in_pid_namespace);
	printf("%-20s %s (%d)\n", "pid ns", ns ? "failed" : "ok", ns);
	return 0;
}
