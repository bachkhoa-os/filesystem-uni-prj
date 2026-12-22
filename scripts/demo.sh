#!/usr/bin/env bash
# Walk through the --full fixtures, showing extinspect beside debugfs. No root.
set -euo pipefail
export LC_ALL=C.UTF-8

die() {
    printf 'demo: %s\n' "$*" >&2
    exit 1
}

pause=0
if [[ ${1:-} == --pause ]]; then
    pause=1
    shift
fi
[[ $# -le 1 ]] || die "usage: $0 [--pause] [fixture-directory]"
cd -- "$(dirname -- "$(realpath -e -- "${BASH_SOURCE[0]}")")/.."
fixtures=${1:-fixtures/sprint4}
cli=build/extinspect
[[ -x $cli ]] || die 'build/extinspect is missing (run make first)'
ext3=$fixtures/ext3.img
ext4=$fixtures/ext4.img
for image in "$ext3" "$ext4"; do
    test -f "$image" && [[ ! -L $image ]] || die "expected a regular image file: $image"
done
[[ -n $(debugfs -R 'stat /lab/far.bin' "$ext3" 2>/dev/null) ]] ||
    die "$fixtures was not made with scripts/make_fixtures.sh --full"
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
before=$(sha256sum -- "$ext3" "$ext4")
step=0

title() {
    if (( pause && step )); then read -rp $'\nEnter để tiếp tục... ' _ </dev/tty; fi
    step=$((step + 1))
    printf '\n=== %d. %s ===\n' "$step" "$1"
}

# Print only the requested report sections of a file in an image.
inspect() {
    local image=$1 path=$2 sections=$3
    printf '\n$ extinspect image %s %s\n' "$image" "$path"
    "$cli" image "$image" "$path" | awk -v want="$sections" \
        '/^\[/ {show = index(want, substr($0, 2, length($0) - 2))} show'
}

reference() {
    local image=$1 request
    shift
    for request; do
        printf '$ debugfs -R "%s" %s\n' "$request" "$image"
        # On a terminal debugfs would open a pager and wait. The pipe avoids that.
        debugfs -R "$request" "$image" 2>/dev/null | cat
    done
}

title 'Tệp có hole trên ext4: A ở byte 0, hole ở byte 4096, B ở byte 8192'
inspect "$ext4" /lab/islands.bin 'inode mapping'
reference "$ext4" 'imap /lab/islands.bin' 'ex /lab/islands.bin'
offset=$("$cli" image "$ext4" /lab/islands.bin | awk '$1 == "DATA" && $2 == 8192 {print $4}')
printf '\nĐọc thẳng 1 byte tại offset %s của image: ' "$offset"
od -An -c -j "$offset" -N 1 "$ext4"

title 'Con trỏ gián tiếp trên ext3: ranh giới block logic 11/12 và 267/268'
inspect "$ext3" /lab/ladder.bin mapping
reference "$ext3" 'bmap /lab/ladder.bin 11' 'bmap /lab/ladder.bin 12' \
    'bmap /lab/ladder.bin 267' 'bmap /lab/ladder.bin 268'

title 'Extent tree depth 1 trên ext4'
inspect "$ext4" /lab/fragmented.bin mapping
reference "$ext4" 'ex /lab/fragmented.bin'

title 'Extent unwritten: đã cấp phát, đọc ra số 0'
inspect "$ext4" /lab/unwritten.bin mapping
reference "$ext4" 'ex /lab/unwritten.bin'

title 'Hard link dùng chung inode, symlink có inode riêng'
for name in islands.bin islands.link islands.sym; do
    "$cli" image "$ext3" "/lab/$name" |
        awk -v name="$name" '$1 == "inode:" {inode = $2} $1 == "mode:" {mode = $2}
            $1 == "links:" {links = $2} END {printf "%-13s inode %-3s mode %s links %s\n", name, inode, mode, links}'
done
reference "$ext3" 'ls -l /lab' | grep -E 'debugfs|islands'

title 'Inode ngoài group 0'
inspect "$ext4" /lab/far.bin inode
reference "$ext4" 'imap /lab/far.bin'

title 'Image hỏng: cho depth của extent tree thành 2 trên một bản sao'
cp --sparse=always -- "$ext4" "$work/broken.img"
offset=$("$cli" image "$ext4" /lab/fragmented.bin | awk '/^image offset:/ {print $3}')
printf '\x02\x00' | dd of="$work/broken.img" bs=1 seek=$((offset + 46)) conv=notrunc status=none
status=0
"$cli" image "$work/broken.img" /lab/fragmented.bin || status=$?
printf 'Mã thoát: %d\n' "$status"
[[ $status == 3 ]] || die 'the damaged copy was not rejected'

title 'Hai image gốc không đổi'
sha256sum -c - <<<"$before"
