#!/usr/bin/env bash
set -euo pipefail

normalizer=scripts/normalize_mapping.awk
expected=$'DATA 0 3 40\nHOLE 3 2 -\nUNWRITTEN 5 2 80\nUNKNOWN 7 1 unknown'
actual=$(awk -v source=extinspect -v size=8 -f "$normalizer" <<'MAP'
[metadata]
size: 8 bytes
[mapping]
kind logical_off_bytes length_bytes device_off_bytes flags
DATA 0 1 40 0x00000000
DATA 1 2 41 0x00000000
HOLE 3 2 - 0x00000000
UNWRITTEN 5 2 80 0x00000800 UNWRITTEN
UNKNOWN 7 1 unknown 0x00000007 LAST UNKNOWN DELALLOC
MAP
)
[[ $actual == "$expected" ]]
actual=$(awk -v source=filefrag -v size=8 -f "$normalizer" <<'FRAG'
Filesystem type is: ef53
File size of sample is 8 (8 block of 1 bytes)
 ext:     logical_offset:        physical_offset: length:   expected: flags:
   0:        0..       2:       40..      42:      3:
   1:        5..       6:       80..      81:      2:         43: unwritten
   2:        7..      11:        0..       0:      0:             last,unknown_loc,delalloc,eof
sample: 2 extents found
FRAG
)
[[ $actual == "$expected" ]]

if awk -v source=extinspect -v size=8 -f "$normalizer" >/dev/null 2>&1 <<'INCOMPLETE'
[mapping]
mapping incomplete (FIEMAP): Input/output error
INCOMPLETE
then
    exit 1
fi

# [synthetic] Adjacent physical blocks can have different allocation states.
expected=$'DATA 0 2048 10240\nHOLE 2048 1024 -\nUNWRITTEN 3072 2 12288'
actual=$(awk -v source=debugfs -v size=3074 -v block_size=1024 -f "$normalizer" <<'BMAP'
debugfs: bmap /lab/file 0
10
debugfs: bmap /lab/file 1
11
debugfs: bmap /lab/file 2
0
debugfs: bmap /lab/file 3
12 (uninit)
BMAP
)
[[ $actual == "$expected" ]]
actual=$(awk -v source=extinspect -v size=3074 -v block_size=1024 -f "$normalizer" <<'IMAGE'
[mapping]
block size: 1024 bytes
DATA 0 2048 10240 10 inode extent 0
HOLE 2048 1024 - - extent gap
UNWRITTEN 3072 2 12288 12 inode extent 1
IMAGE
)
[[ $actual == "$expected" ]]

reject() {
    if awk -v source="$1" -v size=1024 -v block_size=1024 -f "$normalizer" \
        >/dev/null 2>&1 <<<"$2"; then
        printf 'Accepted malformed %s output: %s\n' "$1" "$2" >&2
        exit 1
    fi
}
reject debugfs 'debugfs: bmap /lab/file 0'
reject debugfs $'debugfs: bmap /lab/file 1\n10'
reject debugfs $'debugfs: bmap /lab/file 0\n10 (junk)'
reject debugfs $'debugfs: bmap /lab/file 0\n10\n11'
reject extinspect $'[mapping]\nblock size: 1024 bytes\nDATA 0 1024 10240 11 inode extent 0'
reject extinspect $'[mapping]\nblock size: 4096 bytes\nDATA 0 1024 10240 10 inode extent 0'
printf 'PASS: 11 mapping comparison cases\n'
