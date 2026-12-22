# Sourced by fixture checks after they validate the fixture directory.
normalize() {
    awk -v source="$1" -v size="$2" -v block_size="${4:-0}" \
        -f "$scripts_dir/normalize_mapping.awk" <<<"$3"
}

compare_bmap() {
    local image=$1 path=$2 bs=$3 size=$4 image_map=$5 raw='' reference_map
    local count=$(((size + bs - 1) / bs))
    test -f "$image" && [[ ! -L $image ]] || die "expected a regular image file: $image"
    if (( count )); then
        raw=$(awk -v n="$count" -v file="$path" \
            'BEGIN {for (i = 0; i < n; i++) print "bmap " file " " i}' | debugfs -f - "$image")
        printf 'debugfs bmap\n%s\n' "$raw"
    fi
    reference_map=$(normalize debugfs "$size" "$raw" "$bs")
    printf 'debugfs (normalized)\n%s\nimage (normalized)\n%s\n' "$reference_map" "$image_map"
    diff -u --label 'debugfs bmap' --label 'extinspect image' \
        <(printf '%s\n' "$reference_map") <(printf '%s\n' "$image_map") >&2
}

# Compare the inode number, block group and byte offset with debugfs imap.
compare_location() {
    local image=$1 path=$2 bs=$3 actual=$4 location number group offset
    location=$(debugfs -R "imap $path" "$image")
    printf 'debugfs imap\n%s\n' "$location"
    [[ $location =~ Inode\ ([0-9]+)\ is\ part\ of\ block\ group\ ([0-9]+).*block\ ([0-9]+),\ offset\ (0x[0-9a-f]+) ]] ||
        die "unexpected debugfs imap output for $path"
    number=${BASH_REMATCH[1]} group=${BASH_REMATCH[2]}
    offset=$((BASH_REMATCH[3] * bs + BASH_REMATCH[4]))
    grep -Fxq "inode: $number" <<<"$actual" && grep -Fxq "group: $group" <<<"$actual" &&
        grep -Fxq "image offset: $offset bytes" <<<"$actual" ||
        die "inode location mismatch for $image $path"
}

# The optional fifth and sixth arguments are captured before unmounting.
compare_image() {
    local image=$1 name=$2 cli=$3 bs=$4 reference actual expected inode size sectors
    local image_map metadata tree leaf entry indirect
    test -f "$image" && [[ ! -L $image ]] || die "expected a regular image file: $image"
    reference=$(debugfs -R "stat /lab/$name" "$image")
    actual=$("$cli" image "$image" "/lab/$name")
    printf '\n%s /lab/%s (unmounted)\ndebugfs stat\n%s\nextinspect image\n%s\n' \
        "$image" "$name" "$reference" "$actual"
    expected=$(awk '/^Inode:/ {print $2; exit}' <<<"$reference")
    inode=$(awk '/^inode:/ {print $2; exit}' <<<"$actual")
    size=$(awk '/^User:/ {print $NF}' <<<"$reference")
    sectors=$(awk '/^Links:/ {print $NF}' <<<"$reference")
    [[ $expected =~ ^[1-9][0-9]*$ && $inode == "$expected" ]] ||
        die "inode mismatch for $image /lab/$name"
    compare_location "$image" "/lab/$name" "$bs" "$actual"
    # Bound the bmap batch: no fixture file reaches 10 MB.
    [[ $size =~ ^[0-9]{1,7}$ && $sectors =~ ^[0-9]+$ ]] &&
        grep -Fxq "size: $size bytes" <<<"$actual" &&
        grep -Fxq "allocated: $sectors sectors of 512 B" <<<"$actual" ||
        die "metadata mismatch for $image /lab/$name"
    if (( $# == 6 )); then
        metadata=$(awk '/^\[metadata\]$/ {show=1} /^\[mapping\]$/ {exit} show' <<<"$actual")
        diff -u --label 'GNU stat' --label 'image metadata' \
            <(printf '%s\n' "$5") <(printf '%s\n' "$metadata")
    fi
    if [[ $reference == *'Type: symlink'* ]]; then
        grep -Fxq 'mapping not decoded (symbolic link)' <<<"$actual" ||
            die "missing symlink notice for $image /lab/$name"
        printf 'MATCH: %s/%s symlink inode %d\n' "${image##*/}" "$name" "$inode"
        return
    fi

    if [[ $bs == 4096 && $size != 0 ]]; then
        tree=$(debugfs -R "ex /lab/$name" "$image")
        printf 'debugfs ex\n%s\n' "$tree"
        if [[ $name == fragmented.bin ]]; then
            leaf=$(awk '/^[[:space:]]*0\/[[:space:]]*1[[:space:]]/ {print $(NF-1)}' <<<"$tree")
            [[ $leaf =~ ^[1-9][0-9]*$ ]] || die "missing depth-1 index for $name"
            for entry in 0 1 2 3 4 5; do
                grep -Eq "^DATA $((entry * 8192)) .* inode index 0 -> extent leaf block $leaf, entry $entry$" \
                    <<<"$actual" || die "wrong leaf or entry for $name extent $entry"
            done
        else
            grep -Eq '^[[:space:]]*0/[[:space:]]*0[[:space:]]' <<<"$tree" &&
                grep -Eq 'inode extent 0$' <<<"$actual" || die "missing depth-0 extent for $name"
        fi
    fi
    if [[ $name == ladder.bin ]]; then
        indirect='\(IND\):([0-9]+).*\(DIND\):([0-9]+), \(IND\):([0-9]+)'
        [[ $reference =~ $indirect ]] || die "missing indirect blocks in debugfs stat for $name"
        grep -Fq "i_block[12] -> block ${BASH_REMATCH[1]}[0..255]" <<<"$actual" &&
            grep -Fq "i_block[13] -> block ${BASH_REMATCH[2]}[0] -> block ${BASH_REMATCH[3]}[0]" <<<"$actual" ||
            die "wrong indirect blocks for $name"
    elif [[ $name == islands.bin && $bs == 4096 ]]; then
        grep -Fxq 'HOLE 4096 4096 - - extent gap' <<<"$actual" || die "missing extent gap for $name"
    fi

    image_map=$(normalize extinspect "$size" "$actual" "$bs")
    compare_bmap "$image" "/lab/$name" "$bs" "$size" "$image_map"
    if (( $# == 6 )); then
        diff -u --label 'extinspect live' --label 'extinspect image' \
            <(printf '%s\n' "$6") <(printf '%s\n' "$image_map")
    fi
    printf 'MATCH: %s/%s %d logical blocks of %d bytes\n' "${image##*/}" "$name" "$(((size + bs - 1) / bs))" "$bs"
}
