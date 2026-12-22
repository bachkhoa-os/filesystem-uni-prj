#!/usr/bin/env bash
set -euo pipefail

report_test=$1
fiemap_test=$2
image_test=$3
cli=$4
fixtures=$5
log_dir=$(mktemp -d -- "$6/test-logs.XXXXXX")

suites=('Metadata report' 'FIEMAP' 'Image decoder' 'CLI' 'Mapping diff' 'Fixture images' 'Bad images')
results=('NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN')
counts=(- - - - - - -)
status=0

run_suite() {
    local index=$1 log="$log_dir/$2.log" count
    shift 2

    printf '\n== %s ==\n' "${suites[index]}"
    if "$@" >"$log" 2>&1; then
        results[index]=PASS
        count=$(awk '/^PASS: [0-9]+ / { print $2; exit }' "$log")
        counts[index]=${count:--}
    else
        status=$?
        results[index]=FAIL
        cat -- "$log" >&2
    fi
}

run_suite 0 metadata "$report_test"
run_suite 1 fiemap "$fiemap_test"
run_suite 2 image "$image_test"
run_suite 3 cli bash tests/test_live.sh "$cli"
run_suite 4 mapping-diff bash tests/test_mapping_diff.sh
if [[ -e $fixtures/ext3.img || -e $fixtures/ext4.img ]]; then
    run_suite 5 fixtures bash scripts/check_fixtures.sh "$fixtures" "$cli"
    run_suite 6 bad-images bash tests/test_bad_images.sh "$fixtures" "$cli"
else
    printf '\n== %s ==\nNo fixture images found in %s.\n' "${suites[5]}" "$fixtures"
    results[5]=SKIP
    results[6]=SKIP
fi

border='+-----------------+---------+-------+'
row='| %-15s | %-7s | %5s |\n'
printf '\n== Results ==\n%s\n' "$border"
printf "$row" 'Suite' 'Result' 'Count'
printf '%s\n' "$border"
for index in "${!suites[@]}"; do
    printf "$row" "${suites[index]}" "${results[index]}" "${counts[index]}"
done
printf '%s\nTest logs in %s\n' "$border" "$log_dir"
exit "$status"
