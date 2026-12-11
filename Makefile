KVER   := 6.18.67
KDIR   := build/linux-$(KVER)
JOBS   := $(shell nproc)
CC     := gcc
CFLAGS := -Os -static -nostdlib -nostdinc -ffreestanding -fno-builtin \
          -fno-stack-protector -fno-pie -no-pie -fno-asynchronous-unwind-tables \
          -ffunction-sections -fdata-sections -Wall -Wextra -Ilibc/include
LDFLAGS := -Wl,--gc-sections -s

LIBC_SRC := $(wildcard libc/src/*.c)
LIBC_ASM := libc/arch/x86_64/sigrestore.S libc/arch/x86_64/setjmp.S
LIBC_OBJ := $(LIBC_SRC:%.c=build/%.o) $(LIBC_ASM:%.S=build/%.o)
LIBC_HDR := $(shell find libc -name '*.h')
CRT0     := build/libc/arch/x86_64/crt0.o
BSH_SRC  := $(wildcard bsh/*.c)
CMDS     := $(basename $(notdir $(wildcard cmd/*.c)))
BINS     := build/rootfs/init build/rootfs/bin/bsh $(CMDS:%=build/rootfs/bin/%)
LINK      = mkdir -p $(dir $@) && $(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $< out/libc.a -lgcc -o $@

.PHONY: all kernel run test clean distclean

all: out/bzImage out/initramfs.cpio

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

build/rootfs/init: init/init.c $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

build/rootfs/bin/bsh: $(BSH_SRC) bsh/bsh.h $(CRT0) out/libc.a $(LIBC_HDR)
	mkdir -p $(dir $@)
	$(CC) $(CFLAGS) $(LDFLAGS) $(CRT0) $(BSH_SRC) out/libc.a -lgcc -o $@

build/rootfs/bin/%: cmd/%.c $(CRT0) out/libc.a $(LIBC_HDR)
	$(LINK)

out/initramfs.cpio: $(BINS)
	mkdir -p build/rootfs/dev build/rootfs/proc build/rootfs/sys build/rootfs/tmp out
	cd build/rootfs && find . | cpio -o -H newc --owner=0:0 --quiet > ../../$@

run: all
	qemu-system-x86_64 -accel kvm -accel tcg -m 256M -nographic -no-reboot \
		-kernel out/bzImage -initrd out/initramfs.cpio \
		-append "console=ttyS0 quiet"

test: $(BINS)
	sh tests/run.sh

clean:
	rm -rf out build/libc build/init build/rootfs

distclean:
	rm -rf out build
