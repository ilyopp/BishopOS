CC       = tcc
CFLAGS   = -Ilibc/include
O        = out
LIBC_SRC = $(wildcard libc/src/*.c)
LIBC_ASM = libc/arch/x86_64/sigrestore.S libc/arch/x86_64/setjmp.S libc/arch/x86_64/x87.S libc/arch/x86_64/sha256ni.S libc/arch/x86_64/aesni.S
LIBC_OBJ = $(patsubst %,$(O)/%.o,$(basename $(LIBC_SRC) $(LIBC_ASM)))
CMDS     = $(basename $(notdir $(wildcard cmd/*.c)))
CRT0     = $(O)/crt0.o
RT       = $(O)/libtcc1.a
TCC_RT   = libtcc1 alloca va_list builtin atomic stdatomic dsohandle
LINK     = $(CC) -nostdlib $(CFLAGS) $(CRT0)
LIBS     = $(O)/libc.a $(RT)

DESTDIR  = /tmp/bishop-root

.PHONY: all test install

all: $(O)/bin/bsh $(O)/bin/bpk $(O)/bin/sh $(O)/bin/gunzip $(O)/bin/zcat $(O)/bin/unxz $(O)/bin/xzcat $(O)/bin/bunzip2 $(O)/bin/bzcat $(O)/bin/unzstd $(O)/bin/zstdcat $(O)/bin/sha384sum $(O)/bin/sha512sum $(O)/bin/sha1sum $(O)/bin/md5sum $(O)/bin/userdel $(O)/bin/usermod $(O)/bin/groupadd $(O)/bin/groupdel $(O)/bin/whoami $(O)/bin/swapoff $(O)/bin/pkill $(O)/bin/pidof $(O)/bin/killall $(O)/bin/chgrp $(O)/bin/mknod $(O)/bin/unlink $(O)/bin/base32 $(O)/bin/unexpand $(O)/bin/more $(O)/bin/egrep $(O)/bin/fgrep $(O)/bin/halt $(CMDS:%=$(O)/bin/%) $(O)/sbin/init $(O)/init $(O)/tcc

$(O)/bin/sh: $(O)/bin/bsh
	ln -sf bsh $@

$(O)/bin/gunzip $(O)/bin/zcat: $(O)/bin/gzip
	ln -sf gzip $@

$(O)/bin/egrep $(O)/bin/fgrep: $(O)/bin/grep
	ln -sf grep $@

$(O)/bin/bunzip2 $(O)/bin/bzcat: $(O)/bin/bzip2
	ln -sf bzip2 $@

$(O)/bin/unxz $(O)/bin/xzcat: $(O)/bin/xz
	ln -sf xz $@

$(O)/bin/unzstd $(O)/bin/zstdcat: $(O)/bin/zstd
	ln -sf zstd $@

$(O)/bin/sha384sum $(O)/bin/sha512sum $(O)/bin/sha1sum $(O)/bin/md5sum: $(O)/bin/sha256sum
	ln -sf sha256sum $@

$(O)/bin/userdel $(O)/bin/usermod $(O)/bin/groupadd $(O)/bin/groupdel: $(O)/bin/useradd
	ln -sf useradd $@

$(O)/bin/whoami: $(O)/bin/id
	ln -sf id $@

$(O)/bin/swapoff: $(O)/bin/swapon
	ln -sf swapon $@

$(O)/bin/pkill $(O)/bin/pidof $(O)/bin/killall: $(O)/bin/pgrep
	ln -sf pgrep $@

$(O)/bin/chgrp: $(O)/bin/chown
	ln -sf chown $@

$(O)/bin/mknod: $(O)/bin/mkfifo
	ln -sf mkfifo $@

$(O)/bin/unlink: $(O)/bin/link
	ln -sf link $@

$(O)/bin/base32: $(O)/bin/base64
	ln -sf base64 $@

$(O)/bin/unexpand: $(O)/bin/expand
	ln -sf expand $@

$(O)/bin/more: $(O)/bin/less
	ln -sf less $@

$(O)/bin/halt: $(O)/bin/shutdown
	ln -sf shutdown $@

$(O)/%.o: %.c $(wildcard libc/include/*.h libc/include/*/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(O)/%.o: %.S
	@mkdir -p $(@D)
	$(CC) -c $< -o $@

$(O)/libc.a: $(LIBC_OBJ)
	$(CC) -ar rcs $@ $^

$(CRT0): libc/arch/x86_64/crt0.S
	@mkdir -p $(@D)
	$(CC) -c $< -o $@

$(RT): $(foreach f,$(TCC_RT),$(wildcard tcc/lib/$(f).c tcc/lib/$(f).S))
	@mkdir -p $(O)/rt
	for f in $^; do $(CC) -c $$f -o $(O)/rt/$$(basename $$f).o || exit 1; done
	$(CC) -ar rcs $@ $(O)/rt/*.o

$(O)/bin/bsh: $(wildcard bsh/*.c) bsh/bsh.h $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $(wildcard bsh/*.c) $(LIBS) -o $@
	for c in test [ printf pwd; do ln -sf bsh $(@D)/$$c; done

$(O)/bin/bpk: $(wildcard bpk/*.c) bpk/bpk.h bpk/source.h $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $(wildcard bpk/*.c) $(LIBS) -o $@

$(O)/bin/%: cmd/%.c $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $< $(LIBS) -o $@

$(O)/sbin/init: init/init.c $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $< $(LIBS) -o $@

$(O)/init: init/boot.c $(CRT0) $(LIBS)
	$(LINK) $< $(LIBS) -o $@

$(O)/tcc: $(wildcard tcc/*.c tcc/*.h tcc/*.def) $(CRT0) $(LIBS)
	$(LINK) -DONE_SOURCE=1 -w -fno-strict-aliasing tcc/tcc.c $(LIBS) -o $@

$(O)/crti.o $(O)/crtn.o: $(O)/%.o: libc/arch/x86_64/%.S
	$(CC) -c $< -o $@

$(O)/runmain.o: tcc/lib/runmain.c
	$(CC) -c $< -o $@

test: all
	LIBC_CC="$(CC) -nostdlib -w -I$(abspath libc/include) $(abspath $(CRT0))" \
	LIBC_LIBS="$(abspath $(LIBS))" BIN=$(abspath $(O)/bin) sh tests/run.sh

install: all $(O)/crti.o $(O)/crtn.o $(O)/runmain.o
	mkdir -p $(DESTDIR)/bin $(DESTDIR)/sbin $(DESTDIR)/usr/bin $(DESTDIR)/usr/lib/bishop/include $(DESTDIR)/usr/lib/tcc/include
	mkdir -p $(DESTDIR)/usr/src/bishop/tcc
	cp -a $(O)/bin/* $(DESTDIR)/bin/
	cp $(O)/sbin/init $(DESTDIR)/sbin/init
	cp $(O)/tcc $(DESTDIR)/usr/bin/tcc
	ln -sf tcc $(DESTDIR)/usr/bin/cc
	cp -a libc/include/* $(DESTDIR)/usr/lib/bishop/include/
	cp $(O)/libc.a $(O)/crti.o $(O)/crtn.o $(DESTDIR)/usr/lib/bishop/
	cp $(CRT0) $(DESTDIR)/usr/lib/bishop/crt1.o
	cp $(RT) $(O)/runmain.o $(DESTDIR)/usr/lib/tcc/
	cp -a tcc/include/* $(DESTDIR)/usr/lib/tcc/include/
	cp -a libc bsh bpk cmd init tests recipes native.mk $(DESTDIR)/usr/src/bishop/
	cp -a $(wildcard tcc/*.c tcc/*.h tcc/*.def) tcc/lib tcc/include $(DESTDIR)/usr/src/bishop/tcc/
