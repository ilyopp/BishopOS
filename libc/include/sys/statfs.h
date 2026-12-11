#ifndef _SYS_STATFS_H
#define _SYS_STATFS_H

#define RAMFS_MAGIC 0x858458f6
#define TMPFS_MAGIC 0x01021994
#define EXT4_SUPER_MAGIC 0xef53

struct statfs {
	long f_type;
	long f_bsize;
	unsigned long f_blocks;
	unsigned long f_bfree;
	unsigned long f_bavail;
	unsigned long f_files;
	unsigned long f_ffree;
	int f_fsid[2];
	long f_namelen;
	long f_frsize;
	long f_flags;
	long f_spare[4];
};

int statfs(const char *, struct statfs *);

#endif
