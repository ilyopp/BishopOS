#ifndef BOOT_H
#define BOOT_H

enum { KEY_NONE, KEY_UP, KEY_DOWN, KEY_ENTER, KEY_OTHER };
enum { E_KERNEL, E_OTHER, E_REBOOT, E_POWEROFF, E_SETUP };

struct entry {
	int kind, num;
	char title[64], kernel[64], options[256];
};

#define MAX_ENTRIES 16

extern int con_rows, con_cols;
extern const char *firmware;

void con_clear(void);
void con_at(int row, int col);
void con_text(const char *s, int bright);
int key_wait(int ms);
int file_read(const char *path, char *buf, int size);
int add_platform_entries(struct entry *e, int n, int max);
const char *start(struct entry *e);

void menu(void);
int slen(const char *s);
void scopy(char *d, const char *s, int size);

#endif
