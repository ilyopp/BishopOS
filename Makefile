KVER   := 6.18.67
KDIR   := build/linux-$(KVER)
JOBS   := $(shell nproc)
CC     := gcc
CFLAGS := -Os -static -nostdlib -nostdinc -ffreestanding -fno-builtin \
          -fno-stack-protector -fno-pie -no-pie -fno-asynchronous-unwind-tables \
          -ffunction-sections -fdata-sections -Wall -Wextra -Ilibc/include
LDFLAGS := -Wl,--gc-sections -s

LIBC_SRC := $(wildcard libc/src/*.c)
LIBC_ASM := libc/arch/x86_64/sigrestore.S libc/arch/x86_64/setjmp.S libc/arch/x86_64/x87.S libc/arch/x86_64/sha256ni.S libc/arch/x86_64/aesni.S
LIBC_OBJ := $(LIBC_SRC:%.c=build/%.o) $(LIBC_ASM:%.S=build/%.o)
LIBC_HDR := $(shell find libc -name '*.h')
CRT0     := build/libc/arch/x86_64/crt0.o
BSH_SRC  := $(wildcard bsh/*.c)
BPK_SRC  := $(wildcard bpk/*.c)
CMDS     := $(basename $(notdir $(wildcard cmd/*.c)))
BOOT    := build/boot
BOOTBIN := $(BOOT)/bishop-boot.efi $(BOOT)/mbr.bin $(BOOT)/bios.bin
BOOTCC  := gcc -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-asynchronous-unwind-tables -fno-ident \
	-fcf-protection=none -mgeneral-regs-only -Wall -Wextra
BIOSCC  := $(BOOTCC) -m16 -march=i386 -mstringop-strategy=loop -fno-tree-loop-distribute-patterns
FIRMWARE ?= /usr/lib/firmware
LIVEESP  = EFI/BOOT/BOOTX64.EFI $(BOOT)/bishop-boot.efi EFI/BISHOP/KERNEL.EFI $(UKDIR)/arch/x86/boot/bzImage EFI/BISHOP/BOOT.CFG boot/live.cfg EFI/BISHOP/BACKDROP build/backdrop

BINS     := build/rootfs/init build/rootfs/sbin/init build/rootfs/bin/bsh build/rootfs/bin/bpk $(CMDS:%=build/rootfs/bin/%) build/rootfs/bin/gunzip build/rootfs/bin/zcat build/rootfs/bin/unxz build/rootfs/bin/xzcat build/rootfs/bin/bunzip2 build/rootfs/bin/bzcat build/rootfs/bin/unzstd build/rootfs/bin/zstdcat build/rootfs/bin/sha384sum build/rootfs/bin/sha512sum build/rootfs/bin/sha1sum build/rootfs/bin/md5sum build/rootfs/bin/userdel build/rootfs/bin/usermod build/rootfs/bin/groupadd build/rootfs/bin/groupdel build/rootfs/bin/whoami build/rootfs/bin/swapoff build/rootfs/bin/pkill build/rootfs/bin/pidof build/rootfs/bin/killall build/rootfs/bin/chgrp build/rootfs/bin/mknod build/rootfs/bin/unlink build/rootfs/bin/base32 build/rootfs/bin/unexpand build/rootfs/bin/more build/rootfs/bin/egrep build/rootfs/bin/fgrep build/rootfs/bin/halt
TCC_SRC  := $(wildcard tcc/*.c tcc/*.h) tcc/config.h
SYSROOT  := $(CURDIR)/build/sysroot
TCCDEFS  := -DONE_SOURCE=1 -w -fno-strict-aliasing
TCC_RT   := libtcc1 alloca va_list builtin atomic stdatomic dsohandle runmain
LINK      = mkdir -p $(dir $@) && $(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $< out/libc.a -lgcc -o $@

.PHONY: all commands kernel run test clean distclean disk disk-update disk-reset sysroot test-tcc packages usb dist release iso desktop-iso

all: out/bzImage out/initramfs.cpio

commands: $(BINS)

kernel: out/bzImage

build/linux-$(KVER).tar.xz:
	mkdir -p build
	curl -fL -o $@ https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$(KVER).tar.xz

$(KDIR)/Makefile: build/linux-$(KVER).tar.xz
	tar -C build -xf $<
	touch $@

$(KDIR)/.config: $(KDIR)/Makefile kernel/bishop.config
	$(MAKE) -C $(KDIR) tinyconfig
	cd $(KDIR) && scripts/kconfig/merge_config.sh -m .config ../../kernel/bishop.config
	$(MAKE) -C $(KDIR) olddefconfig

out/bzImage: $(KDIR)/.config
	$(MAKE) -C $(KDIR) -j$(JOBS) bzImage
	mkdir -p out
	cp $(KDIR)/arch/x86/boot/bzImage $@

build/%.o: %.c $(LIBC_HDR)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

build/%.o: %.S
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

out/libc.a: $(LIBC_OBJ)
	mkdir -p out
	ar rcs $@ $^

build/rootfs/init: init/boot.c init/screen.h $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

build/rootfs/sbin/init: init/init.c $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

build/rootfs/bin/bsh: $(BSH_SRC) bsh/bsh.h $(CRT0) out/libc.a $(LIBC_HDR)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $(BSH_SRC) out/libc.a -lgcc -o $@
	for c in test [ printf pwd; do ln -sf bsh $(dir $@)$$c; done

build/rootfs/bin/bpk: $(BPK_SRC) bpk/bpk.h bpk/source.h $(CRT0) out/libc.a $(LIBC_HDR)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $(BPK_SRC) out/libc.a -lgcc -o $@

build/rootfs/bin/gzip build/rootfs/bin/xz build/rootfs/bin/zstd build/rootfs/bin/bzip2 build/rootfs/bin/sha256sum: CFLAGS += -O2

build/libc/src/aes.o build/libc/src/pk.o build/libc/src/curve25519.o build/libc/src/chacha.o build/libc/src/sha512.o build/libc/src/hash.o: CFLAGS += -O2

build/rootfs/bin/gunzip build/rootfs/bin/zcat: build/rootfs/bin/gzip
	ln -sf gzip $@

build/rootfs/bin/egrep build/rootfs/bin/fgrep: build/rootfs/bin/grep
	ln -sf grep $@

build/rootfs/bin/bunzip2 build/rootfs/bin/bzcat: build/rootfs/bin/bzip2
	ln -sf bzip2 $@

build/rootfs/bin/unxz build/rootfs/bin/xzcat: build/rootfs/bin/xz
	ln -sf xz $@

build/rootfs/bin/unzstd build/rootfs/bin/zstdcat: build/rootfs/bin/zstd
	ln -sf zstd $@

build/rootfs/bin/sha384sum build/rootfs/bin/sha512sum build/rootfs/bin/sha1sum build/rootfs/bin/md5sum: build/rootfs/bin/sha256sum
	ln -sf sha256sum $@

build/rootfs/bin/userdel build/rootfs/bin/usermod build/rootfs/bin/groupadd build/rootfs/bin/groupdel: build/rootfs/bin/useradd
	ln -sf useradd $@

build/rootfs/bin/whoami: build/rootfs/bin/id
	ln -sf id $@

build/rootfs/bin/swapoff: build/rootfs/bin/swapon
	ln -sf swapon $@

build/rootfs/bin/pkill build/rootfs/bin/pidof build/rootfs/bin/killall: build/rootfs/bin/pgrep
	ln -sf pgrep $@

build/rootfs/bin/chgrp: build/rootfs/bin/chown
	ln -sf chown $@

build/rootfs/bin/mknod: build/rootfs/bin/mkfifo
	ln -sf mkfifo $@

build/rootfs/bin/unlink: build/rootfs/bin/link
	ln -sf link $@

build/rootfs/bin/base32: build/rootfs/bin/base64
	ln -sf base64 $@

build/rootfs/bin/unexpand: build/rootfs/bin/expand
	ln -sf expand $@

build/rootfs/bin/more: build/rootfs/bin/less
	ln -sf less $@

build/rootfs/bin/halt: build/rootfs/bin/shutdown
	ln -sf shutdown $@

build/rootfs/bin/login: init/screen.h init/ui.h init/greet.h

build/rootfs/bin/%: cmd/%.c $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

build/crt/%.o: libc/arch/x86_64/%.S
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

build/tcc-cross: $(TCC_SRC) $(CRT0) out/libc.a
	$(CC) $(CFLAGS) $(TCCDEFS) -DCONFIG_SYSROOT='"$(SYSROOT)"' -DCONFIG_TCCDIR='"$(SYSROOT)/usr/lib/tcc"' \
		$(LDFLAGS) $(CRT0) tcc/tcc.c out/libc.a -lgcc -o $@

build/usr/bin/tcc: $(TCC_SRC) $(CRT0) out/libc.a
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(TCCDEFS) $(LDFLAGS) $(CRT0) tcc/tcc.c out/libc.a -lgcc -o $@

$(SYSROOT)/.stamp: out/libc.a $(CRT0) build/crt/crti.o build/crt/crtn.o $(LIBC_HDR) $(wildcard tcc/include/*.h)
	rm -rf $(SYSROOT)
	mkdir -p $(SYSROOT)/usr/lib/tcc $(SYSROOT)/usr/lib/bishop
	cp -r libc/include $(SYSROOT)/usr/lib/bishop/include
	cp -r tcc/include $(SYSROOT)/usr/lib/tcc/include
	cp out/libc.a build/crt/crti.o build/crt/crtn.o $(SYSROOT)/usr/lib/bishop/
	cp $(CRT0) $(SYSROOT)/usr/lib/bishop/crt1.o
	touch $@

$(SYSROOT)/usr/lib/tcc/libtcc1.a: build/tcc-cross $(SYSROOT)/.stamp $(wildcard tcc/lib/*)
	rm -rf build/tccrt && mkdir -p build/tccrt
	for f in $(TCC_RT); do \
		src=tcc/lib/$$f.c; [ -f $$src ] || src=tcc/lib/$$f.S; \
		build/tcc-cross -c $$src -o build/tccrt/$$f.o || exit 1; \
	done
	mv build/tccrt/runmain.o $(SYSROOT)/usr/lib/tcc/runmain.o
	build/tcc-cross -ar rcs $@ build/tccrt/*.o

sysroot: $(SYSROOT)/usr/lib/tcc/libtcc1.a

TB     := build/tccbuild
TB_OBJ := $(LIBC_OBJ:build/%=$(TB)/%)

$(TB)/%.o: %.c $(LIBC_HDR) build/tcc-cross
	mkdir -p $(dir $@)
	build/tcc-cross -Ilibc/include -c $< -o $@

$(TB)/%.o: %.S build/tcc-cross
	mkdir -p $(dir $@)
	build/tcc-cross -c $< -o $@

$(TB)/libc.a: $(TB_OBJ)
	build/tcc-cross -ar rcs $@.new $^ && mv $@.new $@

test-tcc: sysroot $(TB)/libc.a $(TB)/libc/arch/x86_64/crt0.o
	mkdir -p $(TB)/bin $(TB)/sbin
	ln -sf bsh $(TB)/bin/sh
	for c in test [ printf pwd; do ln -sf bsh $(TB)/bin/$$c; done
	cp $(TB)/libc/arch/x86_64/crt0.o $(TB)/crt0.o
	build/tcc-cross -nostdlib -Ilibc/include $(TB)/crt0.o $(BSH_SRC) $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/bin/bsh
	build/tcc-cross -nostdlib -Ilibc/include $(TB)/crt0.o $(BPK_SRC) $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/bin/bpk
	for c in $(CMDS); do build/tcc-cross -nostdlib -Ilibc/include $(TB)/crt0.o cmd/$$c.c $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/bin/$$c || exit 1; done
	ln -sf gzip $(TB)/bin/gunzip
	ln -sf grep $(TB)/bin/egrep
	ln -sf grep $(TB)/bin/fgrep
	ln -sf gzip $(TB)/bin/zcat
	ln -sf xz $(TB)/bin/unxz
	ln -sf bzip2 $(TB)/bin/bunzip2
	ln -sf bzip2 $(TB)/bin/bzcat
	ln -sf xz $(TB)/bin/xzcat
	ln -sf zstd $(TB)/bin/unzstd
	ln -sf zstd $(TB)/bin/zstdcat
	ln -sf sha256sum $(TB)/bin/sha384sum
	ln -sf sha256sum $(TB)/bin/sha512sum
	ln -sf sha256sum $(TB)/bin/sha1sum
	ln -sf sha256sum $(TB)/bin/md5sum
	for c in userdel usermod groupadd groupdel; do ln -sf useradd $(TB)/bin/$$c; done
	ln -sf id $(TB)/bin/whoami
	ln -sf swapon $(TB)/bin/swapoff
	for c in pkill pidof killall; do ln -sf pgrep $(TB)/bin/$$c; done
	ln -sf chown $(TB)/bin/chgrp
	ln -sf mkfifo $(TB)/bin/mknod
	ln -sf link $(TB)/bin/unlink
	ln -sf base64 $(TB)/bin/base32
	ln -sf expand $(TB)/bin/unexpand
	ln -sf less $(TB)/bin/more
	ln -sf shutdown $(TB)/bin/halt
	build/tcc-cross -nostdlib -Ilibc/include $(TB)/crt0.o init/init.c $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/sbin/init
	build/tcc-cross -nostdlib -Ilibc/include $(TB)/crt0.o init/boot.c $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/init
	LIBC_CC="$(CURDIR)/build/tcc-cross -nostdlib -w -I$(CURDIR)/libc/include $(CURDIR)/$(TB)/crt0.o" \
	LIBC_LIBS="$(CURDIR)/$(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a" BIN=$(CURDIR)/$(TB)/bin sh tests/run.sh

build/backdrop: branding/wallpaper.c
	mkdir -p build
	$(CC) -O2 -fopenmp -o build/wallpaper $< -lm
	build/wallpaper gray 1920 1080 > $@.new
	mv $@.new $@

out/initramfs.cpio: $(BINS) build/backdrop out/bzImage
	mkdir -p build/rootfs/dev build/rootfs/proc build/rootfs/sys build/rootfs/tmp build/rootfs/newroot out
	rm -f build/rootfs/logo
	cp build/backdrop build/rootfs/backdrop
	ln -sf bsh build/rootfs/bin/sh
	rm -rf build/rootfs/lib/firmware
	mkdir -p build/rootfs/lib/firmware/i915
	tr '\0' '\n' < $(KDIR)/modules.builtin.modinfo | sed -n 's/^[^=]*\.firmware=i915/i915/p' | sort -u | while read -r f; do \
		for e in "" .zst .xz; do \
			[ ! -e "$(FIRMWARE)/$$f$$e" ] || cp -L "$(FIRMWARE)/$$f$$e" "build/rootfs/lib/firmware/$$f$$e"; \
		done; \
	done
	cd build/rootfs && find . | cpio -o -H newc --owner=0:0 --quiet > ../../$@
	printf '070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08Xdev/console\0\0\0' 1 8576 0 0 1 0 0 0 0 5 1 12 0 >> $@
	printf '070701%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08X%08XTRAILER!!!\0\0\0' 0 0 0 0 1 0 0 0 0 0 0 11 0 >> $@

DISK      := out/disk.img
DISK_SIZE := 512M
DISKROOT  := build/diskroot

STAGE     := build/stage
UKDIR     := build/linux-usb
PKGDIR    := out/packages
PACKAGES  := filesystem libc bsh utils make bpk bedit tcc init bishop-src ca-certificates bpk-keys tzdata firmware
SRC_TREE  := $(sort $(shell find libc bsh cmd init boot tests recipes tcc/lib tcc/include -type f) $(TCC_SRC) $(wildcard tcc/*.def) native.mk LICENSE README.md)
OURPATH   := PATH=$(CURDIR)/build/rootfs/bin:$(PATH)

$(STAGE)/.stamp: $(BINS) $(BOOTBIN) build/usr/bin/tcc $(SYSROOT)/usr/lib/tcc/libtcc1.a $(SRC_TREE) $(UKDIR)/arch/x86/boot/bzImage
	rm -rf $(STAGE)
	mkdir -p $(STAGE)/sbin $(STAGE)/usr/bin $(STAGE)/usr/src/bishop
	cp -a build/rootfs/bin $(STAGE)/
	ln -sf bsh $(STAGE)/bin/sh
	cp build/rootfs/sbin/init $(STAGE)/sbin/init
	cp -a $(SYSROOT)/usr/lib $(STAGE)/usr/
	cp build/usr/bin/tcc $(STAGE)/usr/bin/tcc
	ln -sf tcc $(STAGE)/usr/bin/cc
	cp --parents $(SRC_TREE) $(STAGE)/usr/src/bishop/
	mkdir -p $(STAGE)/boot
	cp $(UKDIR)/arch/x86/boot/bzImage $(STAGE)/boot/bishop.efi
	cp $(BOOTBIN) build/backdrop $(STAGE)/boot/
	tr '\0' '\n' < $(UKDIR)/modules.builtin.modinfo | sed -n 's/^[^=]*\.firmware=//p' | sort -u > $(STAGE)/boot/firmware.list
	touch $@

$(PKGDIR)/INDEX: $(STAGE)/.stamp
	ln -sf bsh build/rootfs/bin/sh
	rm -rf $(PKGDIR)
	BISHOP_TREE=$(CURDIR)/$(STAGE) $(OURPATH) bsh recipes/build-all.sh $(PKGDIR)

packages: $(PKGDIR)/INDEX

KEY          ?= $(HOME)/.config/bishop/repo.key
UNPUBLISHED  ?= rust
RELEASE_REPO ?= $(shell sed -n 's|^https://github.com/\([^/]*/[^/]*\)/releases/.*|\1|p' recipes/REPO)

SOURCE_REPO  ?= ilyopp/BishopOS
OVMF         ?= /usr/share/edk2/x64
DIST         := out/dist
PORTS        ?= $(HOME)/.cache/bishop/repo
comma        := ,

bootcheck = cp $(OVMF)/OVMF_VARS.4m.fd out/vars.fd && QRUN_BOOT=disk QRUN_DEVICES="$(1)" \
	QRUN_EXTRA="-m 1G -drive if=pflash,format=raw,readonly=on,file=$(OVMF)/OVMF_CODE.4m.fd -drive if=pflash,format=raw,file=out/vars.fd" \
	timeout 300 python3 tools/qrun.py tools/bootcheck.txt | tr -d '\r' | grep -qx BOOT-OK || { echo "$(2) does not boot"; exit 1; }

dist: $(PKGDIR)/INDEX
	@v=$$(cat recipes/VERSION); for r in $(RELEASE_REPO) $(SOURCE_REPO); do \
		if gh release view "v$$v" -R $$r > /dev/null 2>&1; then echo "v$$v is already published in $$r: raise recipes/VERSION"; exit 1; fi; done
	@git diff --quiet HEAD && git fetch -q && [ "$$(git rev-parse HEAD)" = "$$(git rev-parse @{u})" ] || { echo "commit and push first"; exit 1; }
	$(MAKE) test
	rm -f build/release-root.img
	$(MAKE) usb iso desktop-iso DISK=build/release-root.img
	$(call bootcheck,-drive file=$(ISO)$(comma)media=cdrom,the ISO)
	$(call bootcheck,-drive file=$(DISO)$(comma)media=cdrom,the ISO with the desktop)
	cp $(USB) out/usb-check.img
	$(call bootcheck,-drive file=out/usb-check.img$(comma)format=raw,the USB image)
	rm -f out/usb-check.img out/vars.fd
	rm -rf out/release $(DIST)
	mkdir -p out/release $(DIST)
	cut -f5 $(PORTS)/INDEX | while read -r f; do cp "$(PORTS)/$$f" out/release/; done
	cut -f1 $(PKGDIR)/INDEX | while read -r p; do rm -f out/release/$$p-[0-9]*.bpk; done
	cp $(PKGDIR)/*.bpk out/release/
	for p in $(UNPUBLISHED); do rm -f out/release/$$p-[0-9]*.bpk; done
	build/rootfs/bin/bpk index out/release
	build/rootfs/bin/bpk sign $(KEY) out/release
	v=$$(cat recipes/VERSION); cp $(ISO) $(DIST)/bishop-$$v-x86_64.iso && cp $(DISO) $(DIST)/bishop-$$v-desktop-x86_64.iso && \
		xz -T0 -6 -c $(USB) > $(DIST)/bishop-$$v-x86_64.img.xz && \
		git archive --prefix=bishop-$$v/ HEAD | xz -T0 -6 > $(DIST)/bishop-$$v-src.tar.xz && \
		(cd $(DIST) && sha256sum bishop-* > SHA256SUMS)
	build/rootfs/bin/bpk sign $(KEY) $(DIST)/SHA256SUMS
	v=$$(cat recipes/VERSION); git fetch -q --tags; prev=$$(git tag --sort=-v:refname | head -1); \
		{ echo "Bishop OS $$v."; echo; echo "- \`bishop-$$v-x86_64.iso\`: start it from a DVD, a virtual machine or a USB stick (dd), try Bishop, then install it with \`bishop-install\`."; \
		  echo "- \`bishop-$$v-desktop-x86_64.iso\`: the same with the Sway desktop and Firefox on it, to install them without a network."; \
		  echo "- \`bishop-$$v-x86_64.img.xz\`: the USB stick image (\`xz -d\`, then dd)."; \
		  echo "- \`SHA256SUMS\` and its signature: \`sha256sum -c SHA256SUMS\`, and on Bishop \`bpk verify SHA256SUMS\`."; \
		  echo "- Installed systems update with \`bpk upgrade\`."; echo; echo "Changes:"; \
		  git log --no-merges --format='- %s' $${prev:+$$prev..}HEAD | head -60; } > out/notes.md
	git rev-parse HEAD > out/dist.commit

release:
	@[ "$$(cat out/dist.commit)" = "$$(git rev-parse HEAD)" ] || { echo "run make dist first"; exit 1; }
	v=$$(cat recipes/VERSION); gh release create "v$$v" -R $(RELEASE_REPO) --title "Bishop OS $$v" \
		--notes "Packages of Bishop OS $$v. Installed systems get them with: bpk upgrade" \
		out/release/*.bpk out/release/INDEX out/release/INDEX.sig
	v=$$(cat recipes/VERSION); gh release create "v$$v" -R $(SOURCE_REPO) --target "$$(git rev-parse HEAD)" \
		--title "Bishop OS $$v" --notes-file out/notes.md $(DIST)/*

$(DISKROOT).tar: $(PKGDIR)/INDEX
	rm -rf $(DISKROOT)
	mkdir -p $(DISKROOT)
	$(OURPATH) bpk -r $(CURDIR)/$(DISKROOT) -R $(CURDIR)/$(PKGDIR) install $(PACKAGES) > /dev/null
	cp $(PKGDIR)/*.bpk $(PKGDIR)/INDEX $(DISKROOT)/var/cache/bpk/
	echo root > $(DISKROOT)/etc/autologin
	printf '\nThis is the Bishop OS USB stick. To install Bishop on this computer, type: bishop-install\n' > $(DISKROOT)/etc/motd
	tar --owner=0 --group=0 --numeric-owner -cf $@ -C $(DISKROOT) .

$(DISK): | $(DISKROOT).tar
	mkdir -p out
	rm -f $@.new
	mkfs.ext4 -q -F -b 4096 -L bishop-usb -m 1 -E root_owner=0:0 -d $(DISKROOT).tar $@.new $(DISK_SIZE)
	mv $@.new $@

disk: $(DISK)

disk-update: $(DISKROOT).tar $(DISK)
	e2fsck -fy $(DISK) > /dev/null || [ $$? -eq 1 ]
	{ cd $(DISKROOT) && for d in $$(find bin sbin usr var/cache -type d); do \
		debugfs -R "stat /$$d" $(CURDIR)/$(DISK) 2>/dev/null | grep -q 'Type: directory' || echo "mkdir /$$d"; \
		echo "sif /$$d uid 0"; echo "sif /$$d gid 0"; echo "sif /$$d mode 0x$$(stat -c %f $$d)"; \
	done; for f in $$(find bin sbin usr var/cache ! -type d); do \
		echo "rm /$$f"; \
		if [ -L $$f ]; then echo "symlink /$$f $$(readlink $$f)"; \
		else echo "write $$f /$$f"; echo "sif /$$f mode 0x$$(stat -c %f $$f)"; fi; \
		echo "sif /$$f uid 0"; echo "sif /$$f gid 0"; \
	done; } | (cd $(DISKROOT) && debugfs -w -f - $(CURDIR)/$(DISK)) > /dev/null 2>build/debugfs.log
	! grep -v -e '^debugfs ' -e 'File not found by ext2_lookup' build/debugfs.log
	e2fsck -fn $(DISK) > /dev/null

disk-reset:
	rm -f $(DISK)
	$(MAKE) disk

run: all $(DISK)
	qemu-system-x86_64 -accel kvm -accel tcg -cpu max -m 256M -nographic -no-reboot \
		-kernel out/bzImage -initrd out/initramfs.cpio \
		-drive file=$(DISK),if=virtio,format=raw -nic user,model=virtio-net-pci \
		-append "console=ttyS0 quiet root=/dev/vda rootfstype=ext4"

test: $(BINS)
	sh tests/run.sh

USB   := out/bishop-usb.img

$(UKDIR)/Makefile: build/linux-$(KVER).tar.xz
	mkdir -p $(UKDIR)
	tar -C $(UKDIR) --strip-components=1 -xf $<
	touch $@

$(UKDIR)/arch/x86/boot/bzImage: $(UKDIR)/Makefile $(KDIR)/.config out/initramfs.cpio
	cp $(KDIR)/.config $(UKDIR)/.config
	cd $(UKDIR) && scripts/config -e CMDLINE_BOOL -d CMDLINE_OVERRIDE -d MAC80211_HWSIM --set-str CMDLINE "console=ttyS0 console=tty0 quiet loglevel=3 root=LABEL=BISHOP_LIVE,bishop-usb,bishop rootwait" \
		-d LOGO -e ACPI_BGRT -e FB -e FB_DEVICE -e FRAMEBUFFER_CONSOLE_DEFERRED_TAKEOVER \
		--set-str INITRAMFS_SOURCE $(CURDIR)/out/initramfs.cpio
	$(MAKE) -C $(UKDIR) olddefconfig
	$(MAKE) -C $(UKDIR) -j$(JOBS) bzImage

usb: $(USB)

$(BOOT)/font.h: $(UKDIR)/Makefile
	mkdir -p $(BOOT)
	sed -n '/fontdata_8x16 = {/,/^}/p' $(UKDIR)/lib/fonts/font_8x16.c | sed -n 's/^[[:space:]]*\(0x[0-9a-f][0-9a-f]\),.*/\1/p' | tail -n +$$((32 * 16 + 1)) | head -n $$((95 * 16)) | paste -sd, | sed 's/^/static const unsigned char font[95 * 16] = { /; s/$$/ };/' > $@

$(BOOT)/bishop-boot.efi: boot/efi.c boot/menu.c boot/boot.h $(BOOT)/font.h
	mkdir -p $(BOOT)
	$(BOOTCC) -mno-red-zone -mabi=ms -fshort-wchar -I$(BOOT) -c boot/efi.c -o $(BOOT)/efi.o
	$(BOOTCC) -mno-red-zone -mabi=ms -fshort-wchar -c boot/menu.c -o $(BOOT)/menu.o
	ld -m i386pep --subsystem 10 -e efi_main -nostdlib -s --image-base 0x10000000 -o $@ $(BOOT)/efi.o $(BOOT)/menu.o

$(BOOT)/bios.bin: boot/bios.c boot/bios.S boot/bios.ld boot/menu.c boot/boot.h
	mkdir -p $(BOOT)
	$(BIOSCC) -c boot/bios.c -o $(BOOT)/bios16.o
	$(BIOSCC) -c boot/menu.c -o $(BOOT)/menu16.o
	gcc -m32 -c boot/bios.S -o $(BOOT)/biosS.o
	ld -m elf_i386 -T boot/bios.ld -o $@ $(BOOT)/biosS.o $(BOOT)/bios16.o $(BOOT)/menu16.o

$(BOOT)/mbr.bin: boot/mbr.S
	mkdir -p $(BOOT)
	gcc -m32 -c boot/mbr.S -o $(BOOT)/mbr.o
	ld -m elf_i386 -Ttext=0x7c00 -e _start -o $(BOOT)/mbr.elf $(BOOT)/mbr.o
	objcopy -O binary -j .text $(BOOT)/mbr.elf $@

$(USB): $(UKDIR)/arch/x86/boot/bzImage $(DISK) tools/mkfat.py $(BOOTBIN) boot/live.cfg build/rootfs/bin/bishop-boot
	python3 tools/mkfat.py out/esp.img 64 2048 $(LIVEESP)
	rm -f $@.new
	truncate -s $$(( (2048 + 64 * 2048 + 2048 + 34) * 512 + $$(stat -c %s $(DISK)) )) $@.new
	printf 'label: gpt\nstart=2048, size=64MiB, type=C12A7328-F81F-11D2-BA4B-00A0C93EC93B, name=ESP\nstart=133120, size=%dKiB, type=0FC63DAF-8483-4772-8E79-3D69D8477DE4, name=bishop\n' \
		$$(( $$(stat -c %s $(DISK)) / 1024 )) | sfdisk -q $@.new
	dd if=out/esp.img of=$@.new bs=512 seek=2048 conv=notrunc status=none
	dd if=$(DISK) of=$@.new bs=512 seek=133120 conv=notrunc status=none
	build/rootfs/bin/bishop-boot bios $@.new $(BOOT) > /dev/null
	rm -f out/esp.img
	mv $@.new $@

ISO   := out/bishop.iso
DISO  := out/bishop-desktop.iso
DESKDIR := build/desktop

iso: $(ISO)

desktop-iso: $(DISO)

$(DESKDIR)/INDEX: tools/desktop.sh $(wildcard $(HOME)/.cache/bishop/repo/INDEX) build/rootfs/bin/bpk
	$(OURPATH) sh tools/desktop.sh $(DESKDIR) bishop-sway hyprland firefox

$(DISO): $(DESKDIR)/INDEX
$(DISO): ISOMAP := -map $(DESKDIR) /desktop

$(ISO) $(DISO): $(UKDIR)/arch/x86/boot/bzImage $(DISKROOT).tar tools/mkfat.py $(BOOTBIN) boot/live.cfg build/rootfs/bin/bishop-boot
	python3 tools/mkfat.py $@.efi 24 0 $(LIVEESP)
	rm -f $@.new
	xorriso -report_about WARNING -outdev $@.new -volid BISHOP_LIVE -joliet off -rockridge on \
		-map $(DISKROOT) / $(ISOMAP) -chown_r 0 / -- -chgrp_r 0 / -- \
		-append_partition 2 0xef $@.efi -boot_image any efi_path=--interval:appended_partition_2:all:: \
		-boot_image any platform_id=0xef -boot_image any partition_table=on
	build/rootfs/bin/bishop-boot bios $@.new $(BOOT) > /dev/null
	rm -f $@.efi
	mv $@.new $@

clean:
	rm -rf out build/libc build/init build/rootfs build/boot

distclean:
	rm -rf out build
