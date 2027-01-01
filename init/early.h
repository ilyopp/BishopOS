static void console(void)
{
	int fd = open("/dev/console", O_RDWR | O_NOCTTY);
	if (fd < 0)
		fd = open("/dev/null", O_RDWR);
	if (fd < 0)
		return;
	dup2(fd, 0);
	dup2(fd, 1);
	dup2(fd, 2);
	if (fd > 2)
		close(fd);
}

static void build_env(char *env[64], char **given, const char *drop)
{
	static const char *const defaults[] = { "PATH=/bin:/sbin:/usr/bin:/var/lib/bpk/bin", "HOME=/root", "TERM=linux" };
	int n = 0, i, j, have;
	for (i = 0; i < 3; i++) {
		have = 0;
		for (j = 0; given && given[j]; j++)
			if (!strncmp(given[j], defaults[i], strchr(defaults[i], '=') - defaults[i] + 1) &&
			    strcmp(given[j], "HOME=/"))
				have = 1;
		if (!have)
			env[n++] = (char *)defaults[i];
	}
	for (j = 0; given && given[j] && n < 63; j++)
		if (strcmp(given[j], "HOME=/") && (!drop || strncmp(given[j], drop, strlen(drop))))
			env[n++] = given[j];
	env[n] = NULL;
}
