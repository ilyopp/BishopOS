set -e
root=$1 lower=$2 ports=$3 port=$4 sources=$5
tree=$root/tree
mount -t overlay overlay -o "lowerdir=$lower,upperdir=$root/upper,workdir=$root/work,userxattr" "$tree"
mkdir -p "$tree/branding" "$tree/system/init" "$tree/dev" "$tree/proc" "$tree/sys" "$tree/tmp" "$tree/ports" "$tree/sources" "$tree/out" "$tree/root" "$tree/etc"
for d in null zero full random urandom tty; do
	: > "$tree/dev/$d"
	mount --bind "/dev/$d" "$tree/dev/$d"
done
ln -sfn /proc/self/fd "$tree/dev/fd"
mkdir -p "$tree/dev/shm"
mount -t tmpfs tmpfs "$tree/dev/shm"
mount -t proc proc "$tree/proc"
mount --bind "$ports" "$tree/ports"
mount --bind "$ports/../../branding" "$tree/branding"
mount --bind "$ports/../../system/init" "$tree/system/init"
mount --bind "$sources" "$tree/sources"
mount --bind "$root/out" "$tree/out"
exec env -i PATH=/usr/bin:/usr/sbin:/bin:/sbin HOME=/root TERM=dumb BPK_SOURCES=/sources JOBS="$(nproc)" TMPDIR=/tmp \
	chroot "$tree" /bin/sh -c "${INSIDE:-cd / && exec bpk -f -k build -z -o /out \"/ports/\$1\"}" sh "$port"
