#!/usr/bin/env bash
set -euo pipefail

cli=$1
tmp=$(mktemp -d)
trap 'rm -r -- "$tmp"' EXIT

fail() {
    printf 'FAIL: %s\n' "$*" >&2
    exit 1
}

expect_status() {
    local want=$1 actual=0
    shift
    "$cli" "$@" >"$tmp/stdout" 2>"$tmp/stderr" || actual=$?
    [[ $actual == "$want" ]] || fail "expected exit $want, got $actual for $*"
    [[ ! -s $tmp/stdout ]] || fail "wrote metadata for failed command $*"
    grep -q '^extinspect:' "$tmp/stderr" || fail "missing diagnostic for $*"
}

printf 'extinspect\n' >"$tmp/file with spaces"
chmod 0640 "$tmp/file with spaces"
"$cli" live "$tmp/file with spaces" >"$tmp/stdout" || fail 'could not inspect a regular file'
grep -Fxq '[metadata]' "$tmp/stdout" || fail 'missing metadata heading'
grep -Fxq 'size: 11 bytes' "$tmp/stdout" || fail 'incorrect file size'
grep -Fxq 'permissions: 0640' "$tmp/stdout" || fail 'incorrect permissions'
grep -Eq '^allocated: [0-9]+ sectors of 512 B$' "$tmp/stdout" || fail 'incorrect allocation units'
grep -Fxq '[mapping]' "$tmp/stdout" || fail 'missing mapping heading'

: >"$tmp/empty"
"$cli" live "$tmp/empty" >"$tmp/stdout" || fail 'could not inspect an empty file'
grep -Fxq 'size: 0 bytes' "$tmp/stdout" || fail 'incorrect empty file size'
grep -Fxq 'allocated: 0 sectors of 512 B' "$tmp/stdout" || fail 'incorrect empty file allocation'
grep -Fxq 'no mapping (size 0)' "$tmp/stdout" || fail 'incorrect empty file mapping'

expect_status 1
expect_status 1 live
expect_status 1 live "$tmp/empty" extra
expect_status 1 image "$tmp/empty"
expect_status 1 image "$tmp/empty" relative
expect_status 2 image "$tmp/missing" /
expect_status 3 image "$tmp/empty" /
expect_status 2 live "$tmp/missing"
grep -Fq -- "$tmp/missing" "$tmp/stderr" || fail 'missing path in system diagnostic'

ln -s empty "$tmp/link"
expect_status 2 live "$tmp/link"
grep -Fq 'symlinks are not followed' "$tmp/stderr" || fail 'unclear symlink diagnostic'
mkdir -- "$tmp/dir"
: >"$tmp/dir/file"
ln -s dir "$tmp/dir-link"
expect_status 2 live "$tmp/dir-link/file"
mkfifo "$tmp/pipe"
if timeout 2 "$cli" live "$tmp/pipe" >"$tmp/stdout" 2>"$tmp/stderr"; then
    fail 'accepted a FIFO'
else
    [[ $? == 2 ]] || fail 'FIFO did not promptly return a system error'
fi

fixture_repo=$tmp/fixture-repo
outside=$fixture_repo/outside
mkdir -p -- "$fixture_repo/fixtures" "$fixture_repo/scripts" "$outside" "$tmp/guard-bin"
ln -s -- "$outside" "$fixture_repo/fixtures/escape"
cat >"$tmp/guard-bin/mktemp" <<'EOF'
#!/bin/sh
printf '%s\n' 'fixture script tried to create scratch files before rejecting the path' >&2
exit 1
EOF
chmod +x -- "$tmp/guard-bin/mktemp"

expect_fixture_rejection() {
    local script=$1 directory=$2 expected found
    if PATH="$tmp/guard-bin:$PATH" bash "$fixture_repo/scripts/$script.sh" "$directory" \
        >"$tmp/stdout" 2>"$tmp/stderr"; then
        fail "$script accepted $directory"
    fi
    printf -v expected '%s: fixture directory must be under fixtures/: %q' "$script" "$directory"
    [[ $(<"$tmp/stderr") == "$expected" && $(wc -l <"$tmp/stderr") -eq 1 ]] ||
        fail "$script returned an unexpected error for $directory: $(<"$tmp/stderr")"
    [[ ! -s $tmp/stdout ]] || fail "$script wrote to stdout for $directory"
    found=$(find "$outside" -mindepth 1 -print -quit) ||
        fail "could not check for files outside fixtures/"
    [[ -z $found ]] || fail "$script created files outside fixtures/"
}

fixture_scripts=$(realpath -e -- "$(dirname -- "${BASH_SOURCE[0]}")/../scripts")
fixture_cases=0
for script in make_fixtures check_fixtures check_live; do
    cp -- "$fixture_scripts/$script.sh" "$fixture_repo/scripts/"
    suffix=
    if [[ $script == make_fixtures ]]; then
        suffix=/new
    fi
    expect_fixture_rejection "$script" "$outside$suffix"
    expect_fixture_rejection "$script" "$fixture_repo/fixtures/escape$suffix"
    expect_fixture_rejection "$script" "$fixture_repo/fixtures/../outside$suffix"
    fixture_cases=$((fixture_cases + 3))
done

printf 'PASS: %d cases (13 CLI, %d fixture path rejections)\n' "$((13 + fixture_cases))" "$fixture_cases"
