CC       = tcc
CFLAGS   = -Isystem/libc/include
O        = out
LIBC_SRC = $(wildcard system/libc/src/*.c)
LIBC_ASM = system/libc/arch/x86_64/sigrestore.S system/libc/arch/x86_64/setjmp.S system/libc/arch/x86_64/x87.S system/libc/arch/x86_64/sha256ni.S system/libc/arch/x86_64/aesni.S
LIBC_OBJ = $(patsubst %,$(O)/%.o,$(basename $(LIBC_SRC) $(LIBC_ASM)))

include system/aliases.mk

CMDS     = $(basename $(notdir $(wildcard system/cmd/*.c)))
CRT0     = $(O)/crt0.o
RT       = $(O)/libtcc1.a
TCC_RT   = libtcc1 alloca va_list builtin atomic stdatomic dsohandle
LINK     = $(CC) -nostdlib $(CFLAGS) $(CRT0)
LIBS     = $(O)/libc.a $(RT)

DESTDIR  = /tmp/bishop-root

.PHONY: all test install

all: $(O)/bin/bsh $(O)/bin/bpk $(O)/bin/sh $(alias_names:%=$(O)/bin/%) $(CMDS:%=$(O)/bin/%) $(O)/sbin/init $(O)/init $(O)/tcc

$(O)/bin/sh: $(O)/bin/bsh
	ln -sf bsh $@

$(call alias_rules,$(O)/bin)

$(O)/%.o: %.c $(wildcard system/libc/include/*.h system/libc/include/*/*.h)
	@mkdir -p $(@D)
	$(CC) $(CFLAGS) -c $< -o $@

$(O)/%.o: %.S
	@mkdir -p $(@D)
	$(CC) -c $< -o $@

$(O)/libc.a: $(LIBC_OBJ)
	$(CC) -ar rcs $@ $^

$(CRT0): system/libc/arch/x86_64/crt0.S
	@mkdir -p $(@D)
	$(CC) -c $< -o $@

$(RT): $(foreach f,$(TCC_RT),$(wildcard system/tcc/lib/$(f).c system/tcc/lib/$(f).S))
	@mkdir -p $(O)/rt
	for f in $^; do $(CC) -c $$f -o $(O)/rt/$$(basename $$f).o || exit 1; done
	$(CC) -ar rcs $@ $(O)/rt/*.o

$(O)/bin/bsh: $(wildcard system/bsh/*.c) system/bsh/bsh.h $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $(wildcard system/bsh/*.c) $(LIBS) -o $@
	for c in test [ printf pwd; do ln -sf bsh $(@D)/$$c; done

$(O)/bin/bpk: $(wildcard system/bpk/*.c) system/bpk/bpk.h system/bpk/source.h $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $(wildcard system/bpk/*.c) $(LIBS) -o $@

$(O)/bin/%: system/cmd/%.c $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $< $(LIBS) -o $@

$(O)/sbin/init: system/init/init.c $(CRT0) $(LIBS)
	@mkdir -p $(@D)
	$(LINK) $< $(LIBS) -o $@

$(O)/init: system/init/boot.c $(CRT0) $(LIBS)
	$(LINK) $< $(LIBS) -o $@

$(O)/tcc: $(wildcard system/tcc/*.c system/tcc/*.h system/tcc/*.def) $(CRT0) $(LIBS)
	$(LINK) -DONE_SOURCE=1 -w -fno-strict-aliasing system/tcc/tcc.c $(LIBS) -o $@

$(O)/crti.o $(O)/crtn.o: $(O)/%.o: system/libc/arch/x86_64/%.S
	$(CC) -c $< -o $@

$(O)/runmain.o: system/tcc/lib/runmain.c
	$(CC) -c $< -o $@

test: all
	LIBC_CC="$(CC) -nostdlib -w -I$(abspath system/libc/include) $(abspath $(CRT0))" \
	LIBC_LIBS="$(abspath $(LIBS))" BIN=$(abspath $(O)/bin) sh tests/run.sh

install: all $(O)/crti.o $(O)/crtn.o $(O)/runmain.o
	mkdir -p $(DESTDIR)/bin $(DESTDIR)/sbin $(DESTDIR)/usr/bin $(DESTDIR)/usr/lib/bishop/include $(DESTDIR)/usr/lib/tcc/include
	mkdir -p $(DESTDIR)/usr/src/bishop/system/tcc $(DESTDIR)/usr/src/bishop/packages
	cp -a $(O)/bin/* $(DESTDIR)/bin/
	cp $(O)/sbin/init $(DESTDIR)/sbin/init
	cp $(O)/tcc $(DESTDIR)/usr/bin/tcc
	ln -sf tcc $(DESTDIR)/usr/bin/cc
	cp -a system/libc/include/* $(DESTDIR)/usr/lib/bishop/include/
	cp $(O)/libc.a $(O)/crti.o $(O)/crtn.o $(DESTDIR)/usr/lib/bishop/
	cp $(CRT0) $(DESTDIR)/usr/lib/bishop/crt1.o
	cp $(RT) $(O)/runmain.o $(DESTDIR)/usr/lib/tcc/
	cp -a system/tcc/include/* $(DESTDIR)/usr/lib/tcc/include/
	cp -a system/libc system/bsh system/bpk system/cmd system/init system/aliases.mk $(DESTDIR)/usr/src/bishop/system/
	cp -a $(wildcard system/tcc/*.c system/tcc/*.h system/tcc/*.def) system/tcc/lib system/tcc/include $(DESTDIR)/usr/src/bishop/system/tcc/
	cp -a packages/base $(DESTDIR)/usr/src/bishop/packages/
	cp -a boot tests native.mk LICENSE README.md $(DESTDIR)/usr/src/bishop/
