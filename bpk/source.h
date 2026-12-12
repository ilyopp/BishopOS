#ifndef BPK_SOURCE_H
#define BPK_SOURCE_H

#include <pgp.h>
#include "bpk.h"

#define FETCH_MAX (1ULL << 30)

struct mirror {
	char *url, **alts, *keyname;
	int nalts;
	char **args;
	int nargs;
};

struct source {
	char *name, *type;
	struct mirror *m;
	int nm;
};

struct fpkg {
	char *f[11];
};

enum { F_NAME, F_VERSION, F_ARCH, F_DEPENDS, F_PROVIDES, F_CONFLICTS, F_URL, F_SIZE, F_HASH, F_DESC, F_EXTRA };

extern struct source *sources;
extern int nsources;
extern char **holds;
extern long *solve_asked;
extern size_t nsolve_asked;
extern int nholds;

void load_sources(void);
const char *pinned(const char *name);
int held(const char *spec);
char *foreign_pick(const char *name);
char *foreign_installed(const char *name);
int foreign_autoremove(void);
int cmd_run(int argc, char **argv);
int run_in(const struct source *s, char **argv);
int shim_main(const char *name, char **argv);
void refresh_shims(void);
void keep_needed(const char *type, struct fpkg *inst, size_t n, char *keep);
struct source *find_source(const char *name);
char *source_dir(const struct source *, const char *sub);
char *key_dir(const char *keyname);
struct pgp_keyring *keys_named(const char *keyname);
const char *mirror_keys_for(const struct source *s, const char *url);
int fetch(const char *url, const char *dest);
void save_dates(const char *path, const char *seen, struct buf *dates);
int fetch_max(const char *url, const char *dest, unsigned long long max);
int fetch_checked(const char *url, const char *dest, unsigned long long size, const char *sha256);
int ix_add(struct buf *, const struct fpkg *);
struct fpkg *read_index(const struct source *, size_t *n);
struct fpkg *parse_index(char *text, size_t *n);
void free_index(struct fpkg *, size_t n);
unsigned char *read_bin(const char *path, size_t *len);
size_t b64_decode(const char *in, unsigned char *out, size_t max);

int deb_update(struct source *, struct buf *ix, const char *tmp);
int arch_update(struct source *, struct buf *ix, const char *tmp);
int apk_update(struct source *, struct buf *ix, const char *tmp);
int apk_check_signature(const char *keyname, const unsigned char *data, size_t len, unsigned long long sigend,
			const char *tmp);

int vercmp_type(const char *type, const char *a, const char *b);
int cmd_vercmp(int argc, char **argv);
long *solve(const char *type, struct fpkg *avail, size_t navail, struct fpkg *inst, size_t ninst, char **names,
	    int nnames, int upgrade, char **hold, int nhold, size_t *count);
int foreign_install(char **specs, int n);
int foreign_upgrade(void);
int foreign_remove(char **specs, int n);
int foreign_list(void);
char *foreign_root(const char *spec, const char **name);
struct fpkg *read_installed(size_t *n);
const char *still_needed(const char *type, struct fpkg *inst, size_t n, char **gone, int ngone);
int cmd_update(int argc, char **argv);
int foreign_search(int argc, char **argv);
int foreign_info(const char *spec);

#endif
