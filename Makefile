KVER   := 6.18.67
KSUM   := 5101aecb9198c8153f6915b5f5186333b8e5f01b7f19ae465f39c14dc3a0a54c
KDIR   := build/linux-$(KVER)
JOBS   := $(shell nproc)
CC     := gcc
CFLAGS := -Os -static -nostdlib -nostdinc -ffreestanding -fno-builtin \
          -fno-stack-protector -fno-pie -no-pie -fno-asynchronous-unwind-tables \
          -ffunction-sections -fdata-sections -Wall -Wextra -Isystem/libc/include
LDFLAGS := -Wl,--gc-sections -s

LIBC_SRC := $(wildcard system/libc/src/*.c)
LIBC_ASM := system/libc/arch/x86_64/sigrestore.S system/libc/arch/x86_64/setjmp.S system/libc/arch/x86_64/x87.S system/libc/arch/x86_64/sha256ni.S system/libc/arch/x86_64/aesni.S
LIBC_OBJ := $(LIBC_SRC:%.c=build/%.o) $(LIBC_ASM:%.S=build/%.o)
LIBC_HDR := $(shell find system/libc -name '*.h')
CRT0     := build/system/libc/arch/x86_64/crt0.o
BSH_SRC  := $(wildcard system/bsh/*.c)
BPK_SRC  := $(wildcard system/bpk/*.c)
include system/aliases.mk

CMDS     := $(basename $(notdir $(wildcard system/cmd/*.c)))
BOOT    := build/boot
BOOTBIN := $(BOOT)/bishop-boot.efi $(BOOT)/mbr.bin $(BOOT)/bios.bin
BOOTCC  := gcc -Os -ffreestanding -fno-builtin -fno-stack-protector -fno-pic -fno-asynchronous-unwind-tables -fno-ident \
	-fcf-protection=none -mgeneral-regs-only -Wall -Wextra
BIOSCC  := $(BOOTCC) -m16 -march=i386 -mstringop-strategy=loop -fno-tree-loop-distribute-patterns
FIRMWARE ?= /usr/lib/firmware
LIVEESP  = EFI/BOOT/BOOTX64.EFI $(BOOT)/bishop-boot.efi EFI/BISHOP/KERNEL.EFI $(UKDIR)/arch/x86/boot/bzImage EFI/BISHOP/BOOT.CFG boot/live.cfg EFI/BISHOP/BACKDROP build/backdrop

BINS     := build/rootfs/init build/rootfs/sbin/init build/rootfs/bin/bsh build/rootfs/bin/bpk $(CMDS:%=build/rootfs/bin/%) $(alias_names:%=build/rootfs/bin/%)
TCC_SRC  := $(wildcard system/tcc/*.c system/tcc/*.h) system/tcc/config.h
SYSROOT  := $(CURDIR)/build/sysroot
TCCDEFS  := -DONE_SOURCE=1 -w -fno-strict-aliasing
TCC_RT   := libtcc1 alloca va_list builtin atomic stdatomic dsohandle runmain
LINK      = mkdir -p $(dir $@) && $(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $< out/libc.a -lgcc -o $@

.PHONY: all commands kernel run test clean distclean disk disk-update disk-reset sysroot test-tcc packages usb images dist release iso

all: out/bzImage out/initramfs.cpio

commands: $(BINS)

kernel: out/bzImage

build/linux-$(KVER).tar.xz:
	mkdir -p build
	curl -fL -o $@.part https://cdn.kernel.org/pub/linux/kernel/v6.x/linux-$(KVER).tar.xz
	echo "$(KSUM)  $@.part" | sha256sum -c --quiet -
	mv $@.part $@

$(KDIR)/Makefile: build/linux-$(KVER).tar.xz
	tar -C build -xf $<
	touch $@

$(KDIR)/.config: $(KDIR)/Makefile boot/bishop.config
	$(MAKE) -C $(KDIR) tinyconfig
	cd $(KDIR) && scripts/kconfig/merge_config.sh -m .config ../../boot/bishop.config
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

build/rootfs/init: system/init/boot.c system/init/early.h system/init/screen.h $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

build/rootfs/sbin/init: system/init/init.c system/init/early.h $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

build/rootfs/bin/bsh: $(BSH_SRC) system/bsh/bsh.h $(CRT0) out/libc.a $(LIBC_HDR)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $(BSH_SRC) out/libc.a -lgcc -o $@
	for c in test [ printf pwd; do ln -sf bsh $(dir $@)$$c; done

build/rootfs/bin/bpk: $(BPK_SRC) system/bpk/bpk.h system/bpk/source.h $(CRT0) out/libc.a $(LIBC_HDR)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $(BPK_SRC) out/libc.a -lgcc -o $@

build/rootfs/bin/gzip build/rootfs/bin/xz build/rootfs/bin/zstd build/rootfs/bin/bzip2 build/rootfs/bin/sha256sum: CFLAGS += -O2

build/system/libc/src/aes.o build/system/libc/src/pk.o build/system/libc/src/curve25519.o build/system/libc/src/chacha.o build/system/libc/src/sha512.o build/system/libc/src/hash.o: CFLAGS += -O2

$(call alias_rules,build/rootfs/bin)

build/rootfs/bin/gzip build/rootfs/bin/xz build/rootfs/bin/zstd: system/cmd/unpack.h

build/rootfs/bin/login: system/init/screen.h system/init/ui.h system/init/greet.h system/init/logind.h

build/rootfs/bin/%: system/cmd/%.c $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

build/crt/%.o: system/libc/arch/x86_64/%.S
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c $< -o $@

build/tcc-cross: $(TCC_SRC) $(CRT0) out/libc.a
	$(CC) $(CFLAGS) $(TCCDEFS) -DCONFIG_SYSROOT='"$(SYSROOT)"' -DCONFIG_TCCDIR='"$(SYSROOT)/usr/lib/tcc"' \
		$(LDFLAGS) $(CRT0) system/tcc/tcc.c out/libc.a -lgcc -o $@

build/usr/bin/tcc: $(TCC_SRC) $(CRT0) out/libc.a
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(TCCDEFS) $(LDFLAGS) $(CRT0) system/tcc/tcc.c out/libc.a -lgcc -o $@

$(SYSROOT)/.stamp: out/libc.a $(CRT0) build/crt/crti.o build/crt/crtn.o $(LIBC_HDR) $(wildcard system/tcc/include/*.h)
	rm -rf $(SYSROOT)
	mkdir -p $(SYSROOT)/usr/lib/tcc $(SYSROOT)/usr/lib/bishop
	cp -r system/libc/include $(SYSROOT)/usr/lib/bishop/include
	cp -r system/tcc/include $(SYSROOT)/usr/lib/tcc/include
	cp out/libc.a build/crt/crti.o build/crt/crtn.o $(SYSROOT)/usr/lib/bishop/
	cp $(CRT0) $(SYSROOT)/usr/lib/bishop/crt1.o
	touch $@

$(SYSROOT)/usr/lib/tcc/libtcc1.a: build/tcc-cross $(SYSROOT)/.stamp $(wildcard system/tcc/lib/*)
	rm -rf build/tccrt && mkdir -p build/tccrt
	for f in $(TCC_RT); do \
		src=system/tcc/lib/$$f.c; [ -f $$src ] || src=system/tcc/lib/$$f.S; \
		build/tcc-cross -c $$src -o build/tccrt/$$f.o || exit 1; \
	done
	mv build/tccrt/runmain.o $(SYSROOT)/usr/lib/tcc/runmain.o
	build/tcc-cross -ar rcs $@ build/tccrt/*.o

sysroot: $(SYSROOT)/usr/lib/tcc/libtcc1.a

TB     := build/tccbuild
TB_OBJ := $(LIBC_OBJ:build/%=$(TB)/%)

$(TB)/%.o: %.c $(LIBC_HDR) build/tcc-cross
	mkdir -p $(dir $@)
	build/tcc-cross -Isystem/libc/include -c $< -o $@

$(TB)/%.o: %.S build/tcc-cross
	mkdir -p $(dir $@)
	build/tcc-cross -c $< -o $@

$(TB)/libc.a: $(TB_OBJ)
	build/tcc-cross -ar rcs $@.new $^ && mv $@.new $@

test-tcc: sysroot $(TB)/libc.a $(TB)/system/libc/arch/x86_64/crt0.o
	mkdir -p $(TB)/bin $(TB)/sbin
	ln -sf bsh $(TB)/bin/sh
	for c in test [ printf pwd; do ln -sf bsh $(TB)/bin/$$c; done
	cp $(TB)/system/libc/arch/x86_64/crt0.o $(TB)/crt0.o
	build/tcc-cross -nostdlib -Isystem/libc/include $(TB)/crt0.o $(BSH_SRC) $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/bin/bsh
	build/tcc-cross -nostdlib -Isystem/libc/include $(TB)/crt0.o $(BPK_SRC) $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/bin/bpk
	for c in $(CMDS); do build/tcc-cross -nostdlib -Isystem/libc/include $(TB)/crt0.o system/cmd/$$c.c $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/bin/$$c || exit 1; done
	for a in $(ALIASES); do ln -sf $${a#*:} $(TB)/bin/$${a%:*}; done
	build/tcc-cross -nostdlib -Isystem/libc/include $(TB)/crt0.o system/init/init.c $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/sbin/init
	build/tcc-cross -nostdlib -Isystem/libc/include $(TB)/crt0.o system/init/boot.c $(TB)/libc.a $(SYSROOT)/usr/lib/tcc/libtcc1.a -o $(TB)/init
	LIBC_CC="$(CURDIR)/build/tcc-cross -nostdlib -w -I$(CURDIR)/system/libc/include $(CURDIR)/$(TB)/crt0.o" \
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
OURS      := libc bsh cmd bpk init tcc/lib tcc/include
SRC_TREE  := $(sort $(shell find $(OURS:%=system/%) boot tests packages/base -type f) $(TCC_SRC) $(wildcard system/tcc/*.def) native.mk system/aliases.mk LICENSE README.md)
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
	BISHOP_TREE=$(CURDIR)/$(STAGE) $(OURPATH) bsh packages/base/build-all.sh $(PKGDIR)

packages: $(PKGDIR)/INDEX

KEY          ?= $(HOME)/.config/bishop/repo.key
UNPUBLISHED  ?= rust
RELEASE_REPO ?= $(shell sed -n 's|^https://github.com/\([^/]*/[^/]*\)/releases/.*|\1|p' packages/base/REPO)

SOURCE_REPO  ?= ilyopp/BishopOS
OVMF         ?= /usr/share/edk2/x64
DIST         := out/dist
BUILT         = out/built/$(shell git rev-parse --short HEAD)
comma        := ,

bootcheck = cp $(OVMF)/OVMF_VARS.4m.fd out/vars.fd && QRUN_BOOT=disk QRUN_DEVICES="$(1)" \
	QRUN_EXTRA="-m 1G -drive if=pflash,format=raw,readonly=on,file=$(OVMF)/OVMF_CODE.4m.fd -drive if=pflash,format=raw,file=out/vars.fd" \
	timeout 300 python3 tools/qrun.py tools/bootcheck.txt | tr -d '\r' > out/boot.log; \
	grep -qx BOOT-OK out/boot.log || { tail -n 40 out/boot.log; echo "$(2) does not boot"; exit 1; }

fetched = [ -d $(BUILT)/$(1) ] || { id=$$(gh run list -R $(SOURCE_REPO) -w $(1).yml -c "$$(git rev-parse HEAD)" -s success -L 1 \
	--json databaseId -q '.[].databaseId') && [ -n "$$id" ] || { echo "GitHub has not built $(1) at this commit"; exit 1; }; \
	gh run download $$id -R $(SOURCE_REPO) -n $(2) -D $(BUILT)/$(1); }
attested = gh attestation verify $(2) -R $(SOURCE_REPO) --signer-workflow $(SOURCE_REPO)/.github/workflows/$(1).yml \
	--source-digest "$$(git rev-parse HEAD)" > /dev/null
listed = (cd $(1) && cut -f4,5 INDEX | sed 's/\t/  /' | sha256sum -c --quiet -)

dist: build/rootfs/bin/bpk
	@v=$$(cat packages/base/VERSION); for r in $(RELEASE_REPO) $(SOURCE_REPO); do \
		if gh release view "v$$v" -R $$r > /dev/null 2>&1; then echo "v$$v is already published in $$r: raise packages/base/VERSION"; exit 1; fi; done
	@git diff --quiet HEAD && git fetch -q && [ "$$(git rev-parse HEAD)" = "$$(git rev-parse @{u})" ] || { echo "commit and push first"; exit 1; }
	$(call fetched,image,image)
	$(call fetched,ports,packages)
	for f in $(BUILT)/image/dist/* $(BUILT)/image/packages/INDEX; do $(call attested,image,$$f) || exit 1; done
	$(call attested,ports,$(BUILT)/ports/INDEX)
	$(call listed,$(BUILT)/image/packages)
	$(call listed,$(BUILT)/ports)
	rm -rf out/release $(DIST)
	mkdir -p out/release
	cut -f5 $(BUILT)/ports/INDEX | while read -r f; do cp "$(BUILT)/ports/$$f" out/release/ || exit 1; done
	cut -f1 $(BUILT)/image/packages/INDEX | while read -r p; do rm -f out/release/$$p-[0-9]*.bpk; done
	cp $(BUILT)/image/packages/*.bpk out/release/
	for p in $(UNPUBLISHED); do rm -f out/release/$$p-[0-9]*.bpk; done
	build/rootfs/bin/bpk index out/release
	build/rootfs/bin/bpk sign $(KEY) out/release
	cp -r $(BUILT)/image/dist $(DIST)
	cd $(DIST) && sha256sum bishop-* > SHA256SUMS
	build/rootfs/bin/bpk sign $(KEY) $(DIST)/SHA256SUMS
	v=$$(cat packages/base/VERSION); git fetch -q --tags; prev=$$(git tag --sort=-v:refname | head -1); \
		{ echo "Bishop OS $$v."; echo; echo "- \`bishop-$$v-x86_64.iso\`: start it from a DVD, a virtual machine or a USB stick (dd), try Bishop, then install it with \`bishop-install\`."; \
		  echo "- \`bishop-$$v-x86_64.img.xz\`: the USB stick image (\`xz -d\`, then dd)."; \
		  echo "- \`SHA256SUMS\` and its signature: \`sha256sum -c SHA256SUMS\`, and on Bishop \`bpk verify SHA256SUMS\`."; \
		  echo "- GitHub built these files from the public source and recorded it: \`gh attestation verify FILE -R $(SOURCE_REPO)\`."; \
		  echo "- Installed systems update with \`bpk upgrade\`."; echo; echo "Changes:"; \
		  git log --no-merges --format='- %s' $${prev:+$$prev..}HEAD | head -60; } > out/notes.md
	git rev-parse HEAD > out/dist.commit

images: $(PKGDIR)/INDEX
	$(MAKE) test
	rm -f build/release-root.img
	$(MAKE) usb iso DISK=build/release-root.img
	$(call bootcheck,-drive file=$(ISO)$(comma)media=cdrom,the ISO)
	cp $(USB) out/usb-check.img
	$(call bootcheck,-drive file=out/usb-check.img$(comma)format=raw,the USB image)
	rm -f out/usb-check.img out/vars.fd
	mkdir -p $(DIST)
	v=$$(cat packages/base/VERSION); cp $(ISO) $(DIST)/bishop-$$v-x86_64.iso && \
		xz -T0 -6 -c $(USB) > $(DIST)/bishop-$$v-x86_64.img.xz && \
		git archive --prefix=bishop-$$v/ HEAD | xz -T0 -6 > $(DIST)/bishop-$$v-src.tar.xz

release:
	@[ "$$(cat out/dist.commit)" = "$$(git rev-parse HEAD)" ] || { echo "run make dist first"; exit 1; }
	v=$$(cat packages/base/VERSION); gh release create "v$$v" -R $(RELEASE_REPO) --title "Bishop OS $$v" \
		--notes "Packages of Bishop OS $$v. Installed systems get them with: bpk upgrade" \
		out/release/*.bpk out/release/INDEX out/release/INDEX.sig
	v=$$(cat packages/base/VERSION); gh release create "v$$v" -R $(SOURCE_REPO) --target "$$(git rev-parse HEAD)" \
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
	ln -sf bsh build/rootfs/bin/sh
	sh tests/run.sh

USB   := out/bishop-usb.img

$(UKDIR)/Makefile: | out/bzImage
	mkdir -p $(UKDIR)
	cp -a $(KDIR)/. $(UKDIR)/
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

iso: $(ISO)

$(ISO): $(UKDIR)/arch/x86/boot/bzImage $(DISKROOT).tar tools/mkfat.py $(BOOTBIN) boot/live.cfg build/rootfs/bin/bishop-boot
	python3 tools/mkfat.py $@.efi 24 0 $(LIVEESP)
	rm -f $@.new
	xorriso -report_about WARNING -outdev $@.new -volid BISHOP_LIVE -joliet off -rockridge on \
		-map $(DISKROOT) / -chown_r 0 / -- -chgrp_r 0 / -- \
		-append_partition 2 0xef $@.efi -boot_image any efi_path=--interval:appended_partition_2:all:: \
		-boot_image any platform_id=0xef -boot_image any partition_table=on
	build/rootfs/bin/bishop-boot bios $@.new $(BOOT) > /dev/null
	rm -f $@.efi
	mv $@.new $@

clean:
	rm -rf out build/system build/rootfs build/boot

distclean:
	rm -rf out build
