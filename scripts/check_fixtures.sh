#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

die() {
    printf 'check_fixtures: %s\n' "$*" >&2
    exit 1
}

[[ $# == 1 || $# == 2 ]] || die "usage: $0 <fixture-directory> [extinspect-binary]"
scripts_dir=$(realpath -e -- "$(dirname -- "${BASH_SOURCE[0]}")")
fixtures_path=$scripts_dir/../fixtures
if ! fixtures_root=$(realpath -e -- "$fixtures_path" 2>/dev/null) ||
    [[ ! -d $fixtures_root || -L $fixtures_path ]] ||
    ! fixtures=$(realpath -m -- "$1" 2>/dev/null) ||
    [[ $fixtures != "$fixtures_root" && $fixtures != "$fixtures_root/"* ]]; then
    die "fixture directory must be under fixtures/: $(printf '%q' "$1")"
fi
[[ -d $fixtures ]] || die "expected an existing fixture directory: $fixtures"
if [[ $# == 2 && ! -x $2 ]]; then
    die "cannot run $2"
fi

scratch=$(mktemp -d)
trap 'rm -r -- "$scratch"' EXIT

{
    printf '%4096s' '' | tr ' ' A
    head -c 4096 /dev/zero
    printf '%4096s' '' | tr ' ' B
} >"$scratch/islands.expected"

superblock_field() {
    awk -v field="$1" 'index($0, field ":") == 1 { sub(/^[^:]+:[[:space:]]*/, ""); print }'
}

check_profile() {
    local image=$1 size=$2 expected_features=$3 header
    test -f "$image" && [[ ! -L $image ]] || die "expected a regular image file: $image"
    header=$(dumpe2fs -h "$image")
    printf '\n%s\n%s\n' "$image" "$header"

    [[ $(superblock_field 'Filesystem features' <<<"$header") == "$expected_features" ]] ||
        die "unexpected features in $image"
    [[ $(superblock_field 'Block size' <<<"$header") == "$size" ]] || die "wrong block size in $image"
    [[ $(superblock_field 'Inode size' <<<"$header") == 256 ]] || die "wrong inode size in $image"
    [[ $(superblock_field 'Filesystem state' <<<"$header") == clean ]] || die "unclean image: $image"
    e2fsck -fn "$image" || die "e2fsck failed for $image"
}

check_sparse() {
    local image=$1 hole=$2 last=$3 first_block hole_block last_block
    first_block=$(debugfs -R 'bmap /lab/islands.bin 0' "$image")
    hole_block=$(debugfs -R "bmap /lab/islands.bin $hole" "$image")
    last_block=$(debugfs -R "bmap /lab/islands.bin $last" "$image")
    [[ $first_block =~ ^[1-9][0-9]*$ && $hole_block == 0 && $last_block =~ ^[1-9][0-9]*$ ]] ||
        die "unexpected sparse-file mapping in $image"
    printf 'islands.bin physical blocks at logical blocks 0/%s/%s: %s/%s/%s\n' \
        "$hole" "$last" "$first_block" "$hole_block" "$last_block"
}

check_contents() (
    local image=$1 folder
    folder=$(mktemp -d -- "$scratch/sample.XXXXXX")
    cd -- "$folder"
    debugfs -R 'dump /lab/islands.bin islands.bin' "$image"
    cmp -s -- "$scratch/islands.expected" islands.bin || die "unexpected contents of islands.bin in $image"
    debugfs -R 'dump /lab/empty.bin empty.bin' "$image"
    [[ -f empty.bin && ! -s empty.bin ]] || die "missing or nonempty empty.bin in $image"
)

# Files that only the --full fixtures contain.
check_links() {
    local image=$1 original link symlink location
    original=$(debugfs -R 'stat /lab/islands.bin' "$image")
    link=$(debugfs -R 'stat /lab/islands.link' "$image")
    symlink=$(debugfs -R 'stat /lab/islands.sym' "$image")
    location=$(debugfs -R 'imap /lab/far.bin' "$image")
    [[ $link == "$original" && $link =~ Links:\ 2[[:space:]] ]] ||
        die "islands.link is not a second link to islands.bin in $image"
    [[ $symlink == *'Type: symlink'* && $symlink == *'"islands.bin"'* ]] ||
        die "islands.sym is not a symlink to islands.bin in $image"
    [[ $location =~ block\ group\ [1-9] ]] || die "far.bin is in block group 0 in $image"
    printf '%s\n%s\n%s\n' "$link" "$symlink" "$location"
}

ext3="$fixtures/ext3.img"
ext4="$fixtures/ext4.img"
check_profile "$ext3" 1024 'has_journal filetype sparse_super large_file'
check_sparse "$ext3" 4 8
check_contents "$ext3"
ladder=$(debugfs -R 'stat /lab/ladder.bin' "$ext3")
[[ $ladder == *'(IND)'* && $ladder == *'(DIND)'* ]] || die 'ladder.bin did not cross both indirect boundaries'
for logical in 11 12 267 268; do
    block=$(debugfs -R "bmap /lab/ladder.bin $logical" "$ext3")
    [[ $block =~ ^[1-9][0-9]*$ ]] || die "ladder.bin has no data block at $logical"
    printf 'ladder.bin logical block %s maps to physical block %s\n' "$logical" "$block"
done

check_profile "$ext4" 4096 'has_journal filetype extent sparse_super large_file'
check_sparse "$ext4" 1 2
check_contents "$ext4"
extents=$(debugfs -R 'dump_extents -l /lab/fragmented.bin' "$ext4")
printf '%s\n' "$extents"
awk '/^[[:space:]]*1[[:space:]]*\/[[:space:]]*1[[:space:]]/ { leaves++ }
     END { exit !(leaves == 6) }' <<<"$extents" ||
    die 'fragmented.bin did not produce six extents in a depth-1 tree'

unwritten=$(debugfs -R 'stat /lab/unwritten.bin' "$ext4" 2>/dev/null)
if [[ -n $unwritten ]]; then
    [[ $unwritten == *'Size: 8192'* && $unwritten == *'(0-1[u]):'* ]] ||
        die 'unwritten.bin did not produce two unwritten blocks'
    printf '%s\n' "$unwritten"
fi

names=(islands.bin empty.bin)
if [[ -n $(debugfs -R 'stat /lab/far.bin' "$ext3" 2>/dev/null) ]]; then
    check_links "$ext3"
    check_links "$ext4"
    names+=(islands.link islands.sym far.bin)
fi

if [[ $# == 2 ]]; then
    source "$scripts_dir/compare_image.sh"
    before=$(sha256sum -- "$ext3" "$ext4")
    for name in "${names[@]}"; do
        compare_image "$ext3" "$name" "$2" 1024
        compare_image "$ext4" "$name" "$2" 4096
    done
    compare_image "$ext3" ladder.bin "$2" 1024
    compare_image "$ext4" fragmented.bin "$2" 4096
    if [[ -n $unwritten ]]; then
        compare_image "$ext4" unwritten.bin "$2" 4096
    fi
    sha256sum -c - <<<"$before"
fi

printf 'PASS: 2 clean fixture images and core file layouts\n'
