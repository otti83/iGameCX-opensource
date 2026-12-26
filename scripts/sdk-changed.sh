sdk_changed() {
    for sdk_changed_file in CMakeCache.txt build.ninja Makefile config.status; do
        [ -f "$1/$sdk_changed_file" ] || continue
        if LC_ALL=C grep -aoE '/[A-Za-z0-9_./-]+[0-9]\.sdk' "$1/$sdk_changed_file" | sort -u | grep -Fxvq "$2"; then return 0; fi
    done
    return 1
}
discard_if_sdk_changed() {
    if sdk_changed "$1" "$2"; then echo "configured with another SDK, made again: $1"; rm -rf "$1"; fi
}
