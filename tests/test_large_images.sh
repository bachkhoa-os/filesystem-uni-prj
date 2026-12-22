#!/usr/bin/env bash
# Optional rootless integration test for multi-leaf files and large directories.
set -euo pipefail
export LC_ALL=C
die() { printf 'test_large_images: %s\n' "$*" >&2; exit 1; }

cli=${1:-build/extinspect}
[[ -x $cli ]] || die "cannot run $cli (run make first)"
scripts_dir=$(realpath -e -- "$(dirname -- "${BASH_SOURCE[0]}")/../scripts")
source "$scripts_dir/compare_image.sh"
fixtures=$scripts_dir/../fixtures
[[ ! -L $fixtures ]] || die 'fixtures must not be a symlink'
mkdir -p -- "$fixtures"
work=$(mktemp -d -- "$fixtures/large.XXXXXX")
trap 'rm -r -- "$work"' EXIT

# Four 256-byte directory records per KiB. Interleave file allocation with
# directory growth so ext4 must put directory extents in an external leaf.
mkdir -p "$work/tree/wide"
for ((i=1; i<=1100; ++i)); do
    printf -v name '%0248d' "$i"
    printf 'entry number %d\n' "$i" >"$work/tree/wide/$name"
done

# A leading hole, then 360 data islands. A 4 KiB leaf holds only 340 entries.
dd_cmd=dd
if command -v gnudd >/dev/null; then dd_cmd=gnudd; fi
printf '%4096s' '' | tr ' ' Z >"$work/block"
for ((i=1; i<720; i+=2)); do
    "$dd_cmd" if="$work/block" of="$work/tree/many" bs=4096 seek="$i" conv=notrunc status=none
done

check_path() {
    local image=$1 bs=$2 path=$3 stat_output size number actual count image_map
    test -f "$image" && [[ ! -L $image ]] || die "expected regular image: $image"
    stat_output=$(debugfs -R "stat $path" "$image")
    number=$(awk '/^Inode:/ {print $2; exit}' <<<"$stat_output")
    size=$(awk '/^User:/ {print $NF}' <<<"$stat_output")
    [[ $number =~ ^[1-9][0-9]*$ && $size =~ ^[1-9][0-9]{0,6}$ ]] || die "bad stat for $path"
    actual=$("$cli" image "$image" "$path")
    grep -Fxq "inode: $number" <<<"$actual" && grep -Fxq "size: $size bytes" <<<"$actual" ||
        die "inode or size mismatch for $path"
    compare_location "$image" "$path" "$bs" "$actual" >/dev/null
    count=$(((size + bs - 1) / bs))
    image_map=$(normalize extinspect "$size" "$actual" "$bs")
    compare_bmap "$image" "$path" "$bs" "$size" "$image_map" >/dev/null
    if [[ $path == /wide && $bs == 1024 ]]; then
        grep -Fq 'i_block[13]' <<<"$actual" || die 'missing double indirect directory'
    elif [[ $path == /wide ]]; then
        grep -Fq 'extent leaf block' <<<"$actual" || die 'missing external directory leaf'
    elif [[ $path == /many && $bs == 4096 ]]; then
        grep -Fq 'inode index 1 -> extent leaf block' <<<"$actual" || die 'missing second leaf'
    fi
    if [[ $path == /wide/* ]]; then path="/wide/...${path: -4}"; fi
    printf 'MATCH: %s %s, inode %d, %d blocks\n' "${image##*/}" "$path" "$number" "$count"
}

for fs in ext3 ext4; do
    image=$work/$fs.img
    features=none,has_journal,filetype,sparse_super,large_file
    bs=1024
    if [[ $fs == ext4 ]]; then
        bs=4096
        features+=,extent
    fi
    truncate -s 64M "$image"
    test -f "$image" && [[ ! -L $image ]] || die "expected regular image: $image"
    mke2fs -q -F -t "$fs" -b "$bs" -I 256 -O "$features" -d "$work/tree" "$image"
    e2fsck -fn "$image"
    before=$(sha256sum -- "$image")
    check_path "$image" "$bs" /wide
    check_path "$image" "$bs" /many
    check_path "$image" "$bs" "/wide/$name"
    sha256sum -c - <<<"$before"
done
printf 'PASS: 6 large-image comparisons\n'
