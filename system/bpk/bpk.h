#ifndef BPK_H
#define BPK_H

#include <stddef.h>

#define DB_DIR "var/lib/bpk"

struct entry {
	char type;
	unsigned mode;
	char *data;
	char *path;
};

struct pkg {
	char *name, *version, *release, *desc;
	char **depends, **makedepends, **backup;
	int ndepends, nmakedepends, nbackup;
	unsigned long long size;
	struct entry *ent;
	size_t nent;
};

struct buf {
	char *s;
	size_t len, cap;
};

struct walk {
	struct pkg *p;
	const char *base;
	unsigned long long size;
};

extern const char *root;
extern int force, verbose, nodeps, noscripts, assume_yes, keep_build;

void die(const char *fmt, ...);
void warn(const char *fmt, ...);
void *xmalloc(size_t);
void *xrealloc(void *, size_t);
char **dir_names(const char *dir, int *n);
char *xstrdup(const char *);
char *fmt(const char *f, ...);
void bput(struct buf *, const char *, size_t);
void bprintf(struct buf *, const char *f, ...);
char *rp(const char *rel);
char *read_file(const char *path);
void write_atomic(const char *path, const char *data, size_t len);
void mkdir_p(const char *path, unsigned mode);
void rm_rf(const char *path);
char *make_temp_dir(const char *base);
int run(char *const argv[], const char *out_path);
int hash_file(const char *path, char hex[65]);
char **split_words(const char *s, int *n);
int has_word(char **v, int n, const char *w);
void free_words(char **v, int n);
void free_pkg(struct pkg *);
struct pkg *db_load(const char *name);
int path_ok(const char *path);
void walk_tree(struct walk *, const char *rel);
void lock_db(void);
void setup_db(void);
void load_all(char ***names, int *n, struct pkg ***all);
void free_all(char **names, int n, struct pkg **all);
void copy_file(const char *src, const char *dst);
void install_staged(char *staging, struct pkg *p, char **batch, int nbatch);
int remove_packages(int argc, char **argv);
int repo_remote(const char *);
char *repo_cache(const char *url);
char *repo_fetch(const char *url, const char *sha);
int repo_update_all(int *bad);
int cmd_sign(int argc, char **argv);
int cmd_keygen(int argc, char **argv);
int cmd_verify(int argc, char **argv);
int confirm(const char *title, char **items, int n);
int update_lists(int only_used);
int repo_missing(void);
int lists_missing(void);
int is_foreign_spec(const char *);
const char *pkg_ver(const struct pkg *);

#endif
