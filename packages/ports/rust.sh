while read -r crate number sum; do
	source="$source https://static.crates.io/crates/$crate/$crate-$number.crate"
	sha256sums="$sha256sums $sum"
done < "$RECIPE/crates"
dir=${dir:-$name-$version}

vendored() {
	mkdir -p "$1/vendor" "$1/.cargo"
	while read -r crate number sum; do
		tar --no-same-owner -xzf "$SRC/$crate-$number.crate" -C "$1/vendor"
		printf '{"files":{},"package":"%s"}' "$sum" > "$1/vendor/$crate-$number/.cargo-checksum.json"
	done < "$RECIPE/crates"
	printf '[source.crates-io]\nreplace-with = "vendored"\n[source.vendored]\ndirectory = "vendor"\n[net]\noffline = true\n' > "$1/.cargo/config.toml"
	export CARGO_HOME=$SRC/cargo-home CARGO_TARGET_X86_64_UNKNOWN_LINUX_GNU_LINKER=gcc
}
