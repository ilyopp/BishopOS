ALIASES = gunzip:gzip zcat:gzip \
	egrep:grep fgrep:grep \
	bunzip2:bzip2 bzcat:bzip2 \
	unxz:xz xzcat:xz \
	unzstd:zstd zstdcat:zstd \
	sha384sum:sha256sum sha512sum:sha256sum sha1sum:sha256sum md5sum:sha256sum \
	userdel:useradd usermod:useradd groupadd:useradd groupdel:useradd \
	whoami:id \
	swapoff:swapon \
	pkill:pgrep pidof:pgrep killall:pgrep \
	chgrp:chown \
	mknod:mkfifo \
	unlink:link \
	base32:base64 \
	unexpand:expand \
	more:less \
	halt:shutdown

alias_names = $(foreach a,$(ALIASES),$(firstword $(subst :, ,$(a))))

define alias_rule
$(1)/$(firstword $(subst :, ,$(2))): $(1)/$(lastword $(subst :, ,$(2)))
	ln -sf $$(notdir $$<) $$@
endef

alias_rules = $(foreach a,$(ALIASES),$(eval $(call alias_rule,$(1),$(a))))
