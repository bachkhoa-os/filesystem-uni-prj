#!/usr/bin/env bash
set -euo pipefail
export LC_ALL=C TZ=UTC0

die() {
    printf 'check_live: %s\n' "$*" >&2
    exit 1
}

[[ $# == 1 || $# == 2 || ( $# == 3 && $3 == --probe-delalloc ) ]] ||
    die "usage: $0 <fixture-directory> [extinspect-binary [--probe-delalloc]]"
scripts_dir=$(realpath -e -- "$(dirname -- "${BASH_SOURCE[0]}")")
fixtures_path=$scripts_dir/../fixtures
if ! fixtures_root=$(realpath -e -- "$fixtures_path" 2>/dev/null) ||
    [[ ! -d $fixtures_root || -L $fixtures_path ]] ||
    ! fixtures=$(realpath -m -- "$1" 2>/dev/null) ||
    [[ $fixtures != "$fixtures_root" && $fixtures != "$fixtures_root/"* ]]; then
    die "fixture directory must be under fixtures/: $(printf '%q' "$1")"
fi
[[ -d $fixtures ]] || die "expected an existing fixture directory: $fixtures"

cli=${2:-$scripts_dir/../build/extinspect}
[[ -x $cli ]] || die "cannot run $cli (run make first)"

stat_cmd=stat
if command -v gnustat >/dev/null; then
    stat_cmd=gnustat
fi
stat_version=$("$stat_cmd" --version)
[[ $stat_version == *'GNU coreutils'* ]] || die 'GNU stat is required'
printf '%s\n' "${stat_version%%$'\n'*}"
uname -r
filefrag -V
debugfs -V

mount_as=()
if (( EUID != 0 )); then
    mount_as=(sudo)
fi
mount_dir=$(mktemp -d)
mounted=0
probe_dir=
checked=0
cleanup() {
    if (( mounted )); then
        "${mount_as[@]}" umount -- "$mount_dir" || return 1
    fi
    rmdir -- "$mount_dir"
    if [[ -n $probe_dir ]]; then
        rm -f -- "$probe_dir/ext4.img"
        rmdir -- "$probe_dir"
    fi
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM

reference_time() {
    local label=$1 seconds=${2%% *} human=${2#* } nanoseconds
    if [[ $human == '-' ]]; then
        printf '%s: unavailable\n' "$label"
    else
        nanoseconds=${human#*.}
        printf '%s: %s s + %s ns since Unix epoch\n' "$label" "$seconds" "${nanoseconds%% *}"
    fi
}

reference_report() {
    local -a fields
    mapfile -t fields <<<"$1"
    [[ ${fields[8]} == 512 ]] || die "unexpected GNU stat allocation unit: ${fields[8]}"
    printf '[metadata]\n'
    printf 'inode: %s\nmode: %07o\npermissions: %04o\n' \
        "${fields[0]}" "0x${fields[1]}" "0${fields[2]}"
    printf 'uid: %s\ngid: %s\nlinks: %s\nsize: %s bytes\nallocated: %s sectors of 512 B\n' \
        "${fields[3]}" "${fields[4]}" "${fields[5]}" "${fields[6]}" "${fields[7]}"
    reference_time atime "${fields[9]}"
    reference_time mtime "${fields[10]}"
    reference_time ctime "${fields[11]}"
    reference_time btime "${fields[12]}"
}

compare_file() {
    local fs=$1 name=$2 path="$mount_dir/lab/$2" sample expected actual frag live_map reference_map size
    sample=$("$stat_cmd" --printf '%i\n%f\n%a\n%u\n%g\n%h\n%s\n%b\n%B\n%X %x\n%Y %y\n%Z %z\n%W %w\n' -- "$path")
    size=$(awk 'NR == 7 { print }' <<<"$sample")
    expected=$(reference_report "$sample")
    mounted_meta[$name]=$expected
    checked=$((checked + 1))
    if [[ -L $path ]]; then
        # live refuses the symlink. image must later agree with stat on its inode.
        local status=0
        actual=$("$cli" live "$path" 2>&1) || status=$?
        [[ $status == 2 && $actual == 'extinspect: symlinks are not followed'* ]] ||
            die "live did not refuse the symlink $path"
        printf '\n%s /lab/%s\nGNU stat (normalized)\n%s\nextinspect live\n%s\n' \
            "$fs" "$name" "$expected" "$actual"
        mounted_maps[$name]=
        return
    fi
    actual=$("$cli" live "$path")
    frag=$(filefrag -v -b1 -- "$path")
    printf '\n%s /lab/%s\nGNU stat (raw)\n%s\nGNU stat (normalized)\n%s\nextinspect live\n%s\nfilefrag (raw, byte units)\n%s\n' \
        "$fs" "$name" "$sample" "$expected" "$actual" "$frag"
    diff -u --label 'GNU stat (normalized)' --label 'extinspect live' \
        <(printf '%s\n' "$expected") <(awk '/^\[mapping\]$/ { exit } { print }' <<<"$actual")
    live_map=$(normalize extinspect "$size" "$actual")
    reference_map=$(normalize filefrag "$size" "$frag")
    printf 'extinspect (normalized)\n%s\nfilefrag (normalized)\n%s\n' "$live_map" "$reference_map"
    diff -u --label 'filefrag (normalized)' --label 'extinspect (normalized)' \
        <(printf '%s\n' "$reference_map") <(printf '%s\n' "$live_map")
    if [[ $name == unwritten.bin ]]; then
        [[ $live_map =~ ^UNWRITTEN\ 0\ 8192\ [0-9]+$ ]] ||
            die 'unwritten.bin did not map to 8192 unwritten bytes'
    elif [[ $name == islands.bin || $name == islands.link ]]; then
        grep -Fxq 'HOLE 4096 4096 -' <<<"$live_map" || die 'islands.bin is missing the expected hole'
        [[ $(dd if="$path" bs=1 skip=8192 count=1 status=none) == B ]] ||
            die 'islands.bin is missing B at byte 8192'
    fi
    mounted_maps[$name]=$live_map
}

source "$scripts_dir/compare_image.sh"

check_image() {
    local fs=$1 third_sample=$2 image="$fixtures/$1.img"
    local -A mounted_meta=() mounted_maps=()
    local before bs=1024
    if [[ $fs == ext4 ]]; then bs=4096; fi
    local -a names=(islands.bin empty.bin "$third_sample")
    test -f "$image" && [[ ! -L $image ]] || die "expected a regular image file: $image"
    before=$(sha256sum -- "$image")
    printf 'Before mount: %s\n' "$before"
    "${mount_as[@]}" mount -o loop,ro,noload -- "$image" "$mount_dir"
    mounted=1
    if [[ $fs == ext4 && -f $mount_dir/lab/unwritten.bin ]]; then
        names+=(unwritten.bin)
    fi
    if [[ -f $mount_dir/lab/far.bin ]]; then
        names+=(islands.link islands.sym far.bin)
    fi
    local name
    for name in "${names[@]}"; do
        compare_file "$fs" "$name"
    done
    "${mount_as[@]}" umount -- "$mount_dir"
    mounted=0
    for name in "${names[@]}"; do
        compare_image "$image" "$name" "$cli" "$bs" "${mounted_meta[$name]}" "${mounted_maps[$name]}"
    done
    sha256sum -c - <<<"$before"
}

probe_delalloc() {
    local path actual frag live_map reference_map attempt
    probe_dir=$(mktemp -d -- "$fixtures/delalloc.XXXXXX")
    cp --sparse=always -- "$fixtures/ext4.img" "$probe_dir/ext4.img"
    test -f "$probe_dir/ext4.img" && [[ ! -L $probe_dir/ext4.img ]] ||
        die 'expected a regular ext4 probe image'
    "${mount_as[@]}" mount -o loop,rw -- "$probe_dir/ext4.img" "$mount_dir"
    mounted=1
    if [[ ! -w $mount_dir/lab ]]; then
        printf '\nDelayed allocation probe skipped: fixture /lab is not writable by the caller\n'
        return
    fi
    for attempt in 1 2 3; do
        path="$mount_dir/lab/delalloc-probe-$attempt"
        printf '%4096s' '' >"$path"
        actual=$("$cli" live "$path")
        frag=$(filefrag -v -b1 -- "$path")
        printf '\nDelayed allocation probe %s\nextinspect live\n%s\nfilefrag\n%s\n' \
            "$attempt" "$actual" "$frag"
        if [[ $actual == *' DELALLOC'* && $frag == *delalloc* ]]; then
            live_map=$(normalize extinspect 4096 "$actual")
            reference_map=$(normalize filefrag 4096 "$frag")
            [[ $live_map == 'UNKNOWN 0 4096 unknown' && $live_map == "$reference_map" ]] ||
                die 'delayed allocation did not match filefrag'
            printf 'Observed delayed allocation in both tools\n'
            return
        fi
    done
    printf 'Delayed allocation was not observed by both tools in three attempts\n'
}

check_image ext3 ladder.bin
check_image ext4 fragmented.bin
if [[ ${3:-} == --probe-delalloc ]]; then
    probe_delalloc
fi
printf '\nPASS: %d files matched live, image, GNU stat, filefrag and debugfs across 2 images\n' "$checked"
