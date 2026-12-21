# bytes_lib.sh: what the byte gates share, sourced by diff_bytes.sh,
# cross_bytes.sh, and record.sh. A text is held to its line in
# tests/engine/golden/manifest, its name, its line count, and its sha256,
# and when the manifest keeps the whole text beside the line, under
# golden/text, a text that differs prints the first lines that do.
#
# BYTES_GOLDEN names the golden directory. With BYTES_RECORD set, hold
# appends the text's line to that file and keeps a copy of the text in
# BYTES_TEXTS, so record.sh writes the manifest from the very runs the
# gates make.

# digest FILE: the line count and the sha256 of a text, as the manifest
# spells them
digest() {
    printf '%s %s\n' "$(wc -l < "$1" | tr -d ' ')" "$(sha256sum < "$1" | cut -d' ' -f1)"
}

# hold NAME FILE: the text against the manifest's line for NAME
hold() {
    if [ -n "${BYTES_RECORD:-}" ]; then
        echo "$1 $(digest "$2")" >> "$BYTES_RECORD"
        cp "$2" "$BYTES_TEXTS/$1.txt"
        return 0
    fi
    want=$(awk -v name="$1" '$1 == name {print $2 " " $3}' "$BYTES_GOLDEN/manifest")
    if [ -z "$want" ]; then
        echo "[bytes] the manifest has no line for $1"
        return 1
    fi
    got=$(digest "$2")
    [ "$got" = "$want" ] && return 0
    echo "[bytes] $1: $2 reads $got, the manifest $want"
    # The first lines that differ, when the whole text is kept
    if [ -f "$BYTES_GOLDEN/text/$1.txt.xz" ]; then
        xz -dc "$BYTES_GOLDEN/text/$1.txt.xz" | diff - "$2" | head -20
    fi
    return 1
}

# unpack FIXTURE DEST: one fixture store of tests/engine/fixtures
unpack() {
    xz -dc "$BYTES_FIXTURES/$1.db.xz" > "$2"
}
