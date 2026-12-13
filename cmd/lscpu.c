#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/utsname.h>

static char *field(const char *buf, const char *name, char *out, size_t n)
{
	const char *p = strstr(buf, name), *colon;
	size_t l;
	*out = 0;
	if (!p || !(colon = strchr(p, ':')))
		return out;
	colon += 2;
	l = strcspn(colon, "\n");
	snprintf(out, n, "%.*s", (int)l, colon);
	return out;
}

int main(void)
{
	static char buf[1 << 16];
	char model[256], vendor[64], mhz[64], cache[64], flags[16], online[128] = "", siblings[16], cores[16];
	struct utsname u;
	FILE *f = fopen("/proc/cpuinfo", "r");
	size_t n = f ? fread(buf, 1, sizeof buf - 1, f) : 0;
	int cpus = 0;
	char *p;
	if (f)
		fclose(f);
	buf[n] = 0;
	for (p = buf; (p = strstr(p, "processor\t")); p++)
		cpus++;
	if ((f = fopen("/sys/devices/system/cpu/online", "r"))) {
		if (!fgets(online, sizeof online, f))
			online[0] = 0;
		online[strcspn(online, "\n")] = 0;
		fclose(f);
	}
	uname(&u);
	printf("%-24s%s\n", "Architecture:", u.machine);
	printf("%-24s%d\n", "CPU(s):", cpus);
	if (*online)
		printf("%-24s%s\n", "On-line CPU(s) list:", online);
	if (*field(buf, "vendor_id", vendor, sizeof vendor))
		printf("%-24s%s\n", "Vendor ID:", vendor);
	if (*field(buf, "model name", model, sizeof model))
		printf("%-24s%s\n", "Model name:", model);
	if (*field(buf, "siblings", siblings, sizeof siblings) && *field(buf, "cpu cores", cores, sizeof cores))
		printf("%-24s%d\n%-24s%s\n", "Thread(s) per core:", atoi(siblings) / (atoi(cores) ? atoi(cores) : 1),
		       "Core(s) per socket:", cores);
	if (*field(buf, "cpu MHz", mhz, sizeof mhz))
		printf("%-24s%s\n", "CPU MHz:", mhz);
	if (*field(buf, "cache size", cache, sizeof cache))
		printf("%-24s%s\n", "Cache:", cache);
	p = strstr(buf, "flags");
	if (p && (p = strchr(p, ':'))) {
		size_t l = strcspn(p + 2, "\n");
		snprintf(flags, sizeof flags, "%s", strstr(p, " vmx") && (size_t)(strstr(p, " vmx") - p) < l ? "VT-x" :
						    strstr(p, " svm") && (size_t)(strstr(p, " svm") - p) < l ? "AMD-V" : "");
		if (*flags)
			printf("%-24s%s\n", "Virtualization:", flags);
		printf("%-24s%.*s\n", "Flags:", (int)l, p + 2);
	}
	return 0;
}
