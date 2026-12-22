#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C

if [[ $# != 1 && ( $# != 2 || ( $2 != --with-unwritten && $2 != --full ) ) ]]; then
    printf 'Usage: %s <new-output-directory> [--with-unwritten | --full]\n' "$0" >&2
    exit 1
fi
full=0
if [[ ${2:-} == --full ]]; then full=1; fi

scripts_dir=$(realpath -e -- "$(dirname -- "${BASH_SOURCE[0]}")")
fixtures_path=$scripts_dir/../fixtures
if ! fixtures_root=$(realpath -e -- "$fixtures_path" 2>/dev/null) ||
    [[ ! -d $fixtures_root || -L $fixtures_path ]] ||
    ! output_dir=$(realpath -m -- "$1" 2>/dev/null) ||
    [[ $output_dir != "$fixtures_root" && $output_dir != "$fixtures_root/"* ]]; then
    printf 'make_fixtures: fixture directory must be under fixtures/: %q\n' "$1" >&2
    exit 1
fi

mkdir -m 700 -- "$output_dir"
stage=$(mktemp -d)
trap 'rm -r -- "$stage"' EXIT

# Extra arguments go to mke2fs.
populate_image() {
    local fs=$1 block_size=$2 features=$3 image="$output_dir/$1.img"
    shift 3

    if [[ -e $image || -L $image ]]; then
        printf 'make_fixtures: image path already exists: %q\n' "$image" >&2
        return 1
    fi
    truncate -s 64M -- "$image"
    test -f "$image" && [[ ! -L $image ]] || return 1
    mke2fs -F -t "$fs" -b "$block_size" -I 256 -L "extlab-$fs" \
        -O "none,$features" "$@" -d "$stage/tree" "$image"
}

# debugfs allocates the first free inode, starting in the group of the parent
# directory. Group 0 is already full here, so far.bin must land in a later one.
add_far_file() {
    local image="$output_dir/$1.img" location
    test -f "$image" && [[ ! -L $image ]] || return 1
    debugfs -w -R "write $stage/far /lab/far.bin" "$image"
    location=$(debugfs -R 'imap /lab/far.bin' "$image")
    printf '%s\n' "$location"
    [[ $location =~ block\ group\ [1-9] ]] || {
        printf 'make_fixtures: far.bin is still in block group 0 in %s\n' "$image" >&2
        return 1
    }
}

uname -r
mke2fs -V
mkdir -p -- "$stage/tree/lab"
lab="$stage/tree/lab"
dd_cmd=dd
if command -v gnudd >/dev/null; then
    dd_cmd=gnudd
fi

printf '%4096s' '' | tr ' ' A >"$stage/a"
printf '%4096s' '' | tr ' ' B >"$stage/b"
cp -- "$stage/a" "$lab/islands.bin"
"$dd_cmd" if="$stage/b" of="$lab/islands.bin" bs=4096 seek=2 conv=notrunc status=none
: >"$lab/empty.bin"
ext3_layout=()
ext4_layout=()
if (( full )); then
    ln -- "$lab/islands.bin" "$lab/islands.link"
    ln -s islands.bin "$lab/islands.sym"
    # 16 inodes per group, 11 of them reserved. Eight fillers overflow group 0.
    for ((i = 1; i <= 8; i++)); do : >"$lab/fill-$i"; done
    printf '%4096s' '' | tr ' ' F >"$stage/far"
    ext3_layout=(-N 128)
    ext4_layout=(-g 8192 -N 32)
fi

# Each 1 KiB block contains its logical number as zero-padded ASCII.
for ((block = 0; block <= 268; block++)); do
    printf '%01024d' "$block"
done >"$lab/ladder.bin"
populate_image ext3 1024 has_journal,filetype,sparse_super,large_file "${ext3_layout[@]}"

rm -- "$lab/ladder.bin"
cp -- "$stage/a" "$lab/fragmented.bin"
for ((island = 1; island < 6; island++)); do
    "$dd_cmd" if="$stage/a" of="$lab/fragmented.bin" bs=4096 seek="$((2 * island))" \
        conv=notrunc status=none
done
populate_image ext4 4096 has_journal,extent,filetype,sparse_super,large_file "${ext4_layout[@]}"

if [[ $# == 2 ]]; then
    image="$output_dir/ext4.img"
    test -f "$image" && [[ ! -L $image ]] || {
        printf 'make_fixtures: expected a regular image file: %s\n' "$image" >&2
        exit 1
    }
    : >"$stage/zero"
    {
        printf 'write %s /lab/unwritten.bin\n' "$stage/zero"
        printf 'fallocate /lab/unwritten.bin 0 1\n'
        printf 'set_inode_field /lab/unwritten.bin size 8192\n'
    } >"$stage/unwritten.commands"
    debugfs -w -f "$stage/unwritten.commands" "$image"
    unwritten=$(debugfs -R 'stat /lab/unwritten.bin' "$image")
    printf '%s\n' "$unwritten"
    [[ $unwritten == *'Size: 8192'* && $unwritten == *'(0-1[u]):'* ]] || {
        printf 'make_fixtures: expected two unwritten blocks in %s\n' "$image" >&2
        exit 1
    }
fi

if (( full )); then
    add_far_file ext3
    add_far_file ext4
fi

bash "$scripts_dir/check_fixtures.sh" "$output_dir"
