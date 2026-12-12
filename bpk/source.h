#ifndef BPK_SOURCE_H
#define BPK_SOURCE_H

#include <pgp.h>
#include "bpk.h"

struct mirror {
	char *url;
	char **args;
	int nargs;
};

struct source {
	char *name, *type;
	struct mirror *m;
	int nm;
	struct pgp_keyring keys;
	int keys_loaded;
};

struct fpkg {
	char *f[11];
};

enum { F_NAME, F_VERSION, F_ARCH, F_DEPENDS, F_PROVIDES, F_CONFLICTS, F_URL, F_SIZE, F_HASH, F_DESC, F_EXTRA };

extern struct source *sources;
extern int nsources;

void load_sources(void);
struct source *find_source(const char *name);
char *source_dir(const struct source *, const char *sub);
char *key_dir(const struct source *);
struct pgp_keyring *source_keys(struct source *);
int fetch(const char *url, const char *dest);
int fetch_checked(const char *url, const char *dest, unsigned long long size, const char *sha256);
int ix_add(struct buf *, const struct fpkg *);
struct fpkg *read_index(const struct source *, size_t *n);
void free_index(struct fpkg *, size_t n);
unsigned char *read_bin(const char *path, size_t *len);
size_t b64_decode(const char *in, unsigned char *out, size_t max);

int deb_update(struct source *, struct buf *ix, const char *tmp);
int arch_update(struct source *, struct buf *ix, const char *tmp);
int apk_update(struct source *, struct buf *ix, const char *tmp);
int apk_check_signature(struct source *, const unsigned char *data, size_t len, unsigned long long sigend,
			const char *tmp);

int vercmp_type(const char *type, const char *a, const char *b);
int cmd_vercmp(int argc, char **argv);
int cmd_update(int argc, char **argv);
int foreign_search(int argc, char **argv);
int foreign_info(const char *spec);

#endif
