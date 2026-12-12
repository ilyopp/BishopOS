#!/bin/sh
set -eu
out=$(cd "$(dirname "$0")/.." && pwd)/tests/data/pgp
home=$(mktemp -d)
g() { gpg --homedir "$home" --batch --yes --quiet --pinentry-mode loopback --passphrase '' "$@"; }
mkdir -p "$out"
cd "$out"
printf 'Packages for Bishop\n' > data
g --quick-gen-key 'RSA Test <rsa@test>' rsa4096 sign never
g --quick-gen-key 'Ed Test <ed@test>' ed25519 cert never
ed=$(g --list-keys --with-colons ed@test | awk -F: '/^fpr/{print $10; exit}')
g --quick-add-key "$ed" ed25519 sign never
edsub=$(g --list-keys --with-colons ed@test | awk -F: '/^fpr/{n++} /^fpr/ && n==2{print $10}')
g --quick-add-key "$ed" ed25519 sign never
gone=$(g --list-keys --with-colons ed@test | awk -F: '/^fpr/{n++} /^fpr/ && n==3{print $10}')
g -u "$gone!" --detach-sign -o revoked.sig data
printf 'key 2\nrevkey\ny\n0\n\ny\nsave\n' | g --command-fd 0 --edit-key "$ed" >/dev/null 2>&1
g --faked-system-time 20200101T000000 --quick-gen-key 'Old Test <old@test>' rsa2048 sign 2021-01-01
g --export --armor rsa@test > rsa.asc
g --export ed@test > ed.gpg
g --export old@test > old.gpg
g --export --armor rsa@test ed@test > both.asc
g -u rsa@test --detach-sign -o rsa.sig data
g -u "$edsub!" --armor --detach-sign -o ed.asc data
g --faked-system-time 20200601T000000 -u old@test --detach-sign -o old-valid.sig data
g -u rsa@test --digest-algo SHA1 --detach-sign -o sha1.sig data 2>/dev/null || true
printf 'Origin: Bishop\nLabel: test  \n- dashed line\n\nLast\n' > clear-body
g -u rsa@test --clearsign -o clear.asc clear-body
i=0; while [ $i -lt 600 ]; do echo "Filename: pool/p$i.deb"; i=$((i+1)); done > big-body
printf -- '- \n- -----BEGIN PGP SIGNATURE-----\n' >> big-body
g -u rsa@test --clearsign -o big.asc big-body
g --faked-system-time 20400101T000000 -u rsa@test --detach-sign -o future.sig data
g --list-keys --with-colons rsa@test | awk -F: '/^fpr/{print $10; exit}' > rsa.fpr
gpgconf --homedir "$home" --kill all
rm -r "$home"
