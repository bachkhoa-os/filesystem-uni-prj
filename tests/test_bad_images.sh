#!/usr/bin/env bash
# Damage private copies of the fixture images, one field at a time. Every copy
# must be rejected with status 3, no report, and the exact place of the fault.
set -euo pipefail
export LC_ALL=C

# Colour the status words on a terminal, also when a command typed there pipes
# them through tail. Logs redirect stderr too, so they stay plain.
color=false
if [[ -t 2 && ( -t 1 || -p /dev/stdout ) && ${TERM-} != dumb && -z ${NO_COLOR+set} ]]; then
    color=true
fi

# paint <fd> <colour> <word>
paint() {
    if $color; then
        printf '\033[%sm%s\033[0m' "$2" "$3" >&"$1"
    else
        printf '%s' "$3" >&"$1"
    fi
}

fail() {
    paint 2 '1;31' FAIL
    printf ': %s\n' "$*" >&2
    exit 1
}

[[ $# == 2 ]] || fail "usage: $0 <fixture-directory> <extinspect-binary>"
fixtures=$1
cli=$2
for image in "$fixtures"/ext{3,4}.img; do
    test -f "$image" && [[ ! -L $image ]] || fail "expected a regular image file: $image"
done
dd_cmd=dd
if command -v gnudd >/dev/null; then dd_cmd=gnudd; fi
work=$(mktemp -d)
trap 'rm -r -- "$work"' EXIT
before=$(sha256sum -- "$fixtures"/ext{3,4}.img)
cases=0

# poke <offset> <width> <value>: write one little-endian field into the copy.
poke() {
    local offset=$1 width=$2 value=$3 bytes='' i
    for ((i = 0; i < width; i++)); do
        printf -v bytes '%s\\x%02x' "$bytes" $((value >> (8 * i) & 255))
    done
    printf "$bytes" | "$dd_cmd" of="$copy" bs=1 seek="$offset" conv=notrunc status=none
}

inode_offset() {
    local location
    location=$(debugfs -R "imap $2" "$fixtures/$1.img" 2>/dev/null)
    [[ $location =~ block\ ([0-9]+),\ offset\ (0x[0-9a-f]+) ]] || fail "cannot locate $2 in $1.img"
    printf '%d\n' $((BASH_REMATCH[1] * $3 + BASH_REMATCH[2]))
}

# reject <fs> <path> <expected message> <command...>: the command damages $copy.
reject() {
    local fs=$1 path=$2 expected=$3 status=0
    shift 3
    copy=$work/$fs.img
    cp --sparse=always -- "$fixtures/$fs.img" "$copy"
    "$cli" image "$copy" "$path" >/dev/null || fail "undamaged $fs.img was rejected for $path"
    "$@"
    "$cli" image "$copy" "$path" >"$work/stdout" 2>"$work/stderr" || status=$?
    [[ $status == 3 ]] || fail "expected exit 3, got $status for: $expected"
    [[ ! -s $work/stdout ]] || fail "printed a report for: $expected"
    grep -Fq -- "$expected" "$work/stderr" || fail "expected '$expected', got '$(<"$work/stderr")'"
    paint 1 '1;33' REJECTED
    printf ' %s %s: %s\n' "$fs.img" "$path" "$(sed "s|$work/||" "$work/stderr")"
    cases=$((cases + 1))
}

ladder=$(inode_offset ext3 /lab/ladder.bin 1024)
fragmented=$(inode_offset ext4 /lab/fragmented.bin 4096)
[[ $(debugfs -R 'stat /lab/ladder.bin' "$fixtures/ext3.img" 2>/dev/null) =~ \(DIND\):([0-9]+) ]] ||
    fail 'cannot find the double indirect block of ladder.bin'
double=${BASH_REMATCH[1]}
leaf=$(debugfs -R 'ex /lab/fragmented.bin' "$fixtures/ext4.img" 2>/dev/null |
    awk '/^[[:space:]]*0\/[[:space:]]*1[[:space:]]/ {print $(NF-1)}')
[[ $leaf =~ ^[1-9][0-9]*$ ]] || fail 'cannot find the extent leaf of fragmented.bin'

for fs in ext3 ext4; do
    bs=1024 incompat=0x02 file=/lab/ladder.bin
    if [[ $fs == ext4 ]]; then bs=4096 incompat=0x42 file=/lab/fragmented.bin; fi
    reject $fs $file 'at image byte 1080' poke 1080 2 0
    reject $fs $file 'filesystem is not clean' poke 1082 2 0
    reject $fs $file 'filesystem needs journal recovery' poke 1120 4 $((incompat | 4))
    reject $fs $file '; unexpected: 64bit' poke 1120 4 $((incompat | 0x80))
    reject $fs $file '; unexpected: metadata_csum' poke 1124 4 0x403
    reject $fs $file '; missing: has_journal' poke 1116 4 0
    reject $fs $file 'truncated image' truncate -s 32M "$work/$fs.img"
    directory=$(debugfs -R 'bmap /lab 0' "$fixtures/$fs.img" 2>/dev/null)
    reject $fs $file "invalid directory record length" poke $((directory * bs + 4)) 2 3
    grep -Fq "at image byte $((directory * bs))" "$work/stderr" || fail "wrong directory record offset in $fs.img"
done

reject ext3 /lab/ladder.bin 'invalid block range' poke $((ladder + 40)) 4 65536
grep -Fq 'at filesystem block 65536' "$work/stderr" || fail 'wrong direct pointer in diagnostic'
reject ext3 /lab/ladder.bin 'repeated mapping block' poke $((double * 1024)) 4 "$double"
grep -Fq "at filesystem block $double" "$work/stderr" || fail 'wrong cyclic block in diagnostic'
reject ext3 /lab/ladder.bin 'triple indirect blocks are unsupported' poke $((ladder + 4)) 4 $((65804 * 1024 + 1))
reject ext4 /lab/fragmented.bin 'invalid or unsupported extent depth' poke $((fragmented + 46)) 2 2
grep -Fq "at image byte $((fragmented + 46))" "$work/stderr" || fail 'wrong depth offset in diagnostic'
reject ext4 /lab/fragmented.bin 'invalid extent header' poke $((leaf * 4096)) 2 0
reject ext4 /lab/fragmented.bin 'invalid block range' poke $((leaf * 4096 + 12 + 5 * 12 + 8)) 4 16384
grep -Fq 'at filesystem block 16384' "$work/stderr" || fail 'wrong extent block in diagnostic'

sha256sum -c - <<<"$before" >/dev/null || fail 'an original image changed'
paint 1 '1;32' PASS
printf ': %d damaged image copies rejected\n' "$cases"
