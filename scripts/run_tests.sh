#!/usr/bin/env bash
set -euo pipefail

# A UTF-8 terminal gets a Vietnamese report in the same layout as extinspect.
# Pipes, logs and other terminals keep the plain "== Suite ==" format.
terminal=false color=false width=80
if [[ -t 1 && ${TERM-} != dumb && $(locale charmap 2>/dev/null) == UTF-8 ]]; then
    terminal=true
    [[ -n ${NO_COLOR+set} ]] || color=true
    size=$(stty size <&1 2>/dev/null) || size=''
    [[ ${size#* } =~ ^[1-9][0-9]*$ ]] && width=${size#* }
fi

paint() {
    if $color; then printf '\033[%sm%s\033[0m' "$1" "$2"; else printf '%s' "$2"; fi
}

rule() {
    local line
    printf -v line '%*s' "$2" ''
    paint 2 "${line// /$1}"
}

heading() {
    paint '1;36' "$1"
    printf '\n'
    rule "$2" "$width"
    printf '\n'
}

# printf pads by bytes, so pad Vietnamese text by characters instead.
pad() {
    printf '%s%*s' "$2" $(($1 - ${#2})) ''
}

field() {
    printf '  '
    paint 2 "$(pad 14 "$1")"
    paint 1 "$2"
    printf '\n'
}

# make calls this before it compiles, so the title is on screen during the build.
if [[ $1 == --start ]]; then
    if $terminal; then
        heading 'EXTINSPECT  /  KIỂM THỬ' ━
        field 'Bản dựng' "$2"
        field 'Bộ mẫu' "$3"
    else
        printf 'extinspect tests (%s)\n\n== Build ==\n' "$2"
    fi
    exit
fi

report_test=$1
fiemap_test=$2
image_test=$3
cli=$4
fixtures=$5
log_dir=$(mktemp -d -- "$6/test-logs.XXXXXX")

suites=('Metadata report' 'FIEMAP' 'Image decoder' 'CLI' 'Mapping diff' 'Fixture images' 'Bad images')
titles=('Báo cáo metadata' 'FIEMAP' 'Giải mã image' 'Dòng lệnh (CLI)' 'So sánh ánh xạ' 'Image mẫu' 'Image hỏng')
covers=('Các trường metadata, in ra terminal và pipe'
    'Nhiều batch, hole, cờ và lỗi ioctl'
    'Superblock, inode, đường dẫn, ánh xạ block'
    'Mã thoát, thông báo lỗi, đường dẫn sai'
    'Script chuẩn hóa ánh xạ dùng khi đối chiếu'
    'Image ext3 và ext4 thật so với debugfs'
    'Bản sao bị làm hỏng phải bị từ chối')
results=('NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN' 'NOT RUN')
counts=(- - - - - - -)
failed_logs=()
status=0

# The description column needs 88 cells; narrow terminals go without it.
wide=false
((width < 88)) || wide=true

row() {
    local index=$1 code text
    case ${results[index]} in
        PASS) code='1;32' text='ĐẠT' ;;
        FAIL) code='1;31' text='LỖI' ;;
        SKIP) code='1;33' text='BỎ QUA' ;;
        *) code=2 text='ĐANG CHẠY' ;;
    esac
    printf '  %-3s  ' "$((index + 1))"
    pad 16 "${titles[index]}"
    printf '  %5s    ' "${counts[index]}"
    paint "$code" "$(pad 9 "$text")"
    if $wide; then printf '  %s' "${covers[index]}"; fi
}

finish_row() {
    printf '\r\033[K'
    row "$1"
    printf '\n'
}

table_head() {
    printf '\n'
    heading 'CÁC NHÓM KIỂM THỬ' ─
    paint 1 "  #    $(pad 16 'Nhóm')  Số ca    $(pad 9 'Kết quả')"
    if $wide; then paint 1 '  Nội dung'; fi
    printf '\n  '
    rule ─ 1
    printf '    '
    rule ─ 16
    printf '  '
    rule ─ 5
    printf '    '
    rule ─ 9
    if $wide; then printf '  '; rule ─ 43; fi
    printf '\n'
}

run_suite() {
    local index=$1 log="$log_dir/$2.log" count
    shift 2

    if ! $terminal; then
        printf '\n== %s ==\n' "${suites[index]}"
    else
        results[index]=RUNNING
        row "$index"
    fi
    if "$@" >"$log" 2>&1; then
        results[index]=PASS
        count=$(awk '/^PASS: [0-9]+ / { print $2; exit }' "$log")
        counts[index]=${count:--}
    else
        status=$?
        results[index]=FAIL
        if $terminal; then failed_logs+=("$log"); else cat -- "$log" >&2; fi
    fi
    if $terminal; then finish_row "$index"; fi
}

if $terminal; then table_head; fi
run_suite 0 metadata "$report_test"
run_suite 1 fiemap "$fiemap_test"
run_suite 2 image "$image_test"
run_suite 3 cli bash tests/test_live.sh "$cli"
run_suite 4 mapping-diff bash tests/test_mapping_diff.sh
if [[ -e $fixtures/ext3.img || -e $fixtures/ext4.img ]]; then
    run_suite 5 fixtures bash scripts/check_fixtures.sh "$fixtures" "$cli"
    run_suite 6 bad-images bash tests/test_bad_images.sh "$fixtures" "$cli"
else
    results[5]=SKIP
    results[6]=SKIP
    if $terminal; then
        finish_row 5
        finish_row 6
        printf '\n  Không có image mẫu trong %s.\n' "$fixtures"
    else
        printf '\n== %s ==\nNo fixture images found in %s.\n' "${suites[5]}" "$fixtures"
    fi
fi

if $terminal; then
    passed=0 failed=0 skipped=0 checks=0
    for index in "${!suites[@]}"; do
        case ${results[index]} in
            PASS) passed=$((passed + 1)) ;;
            FAIL) failed=$((failed + 1)) ;;
            SKIP) skipped=$((skipped + 1)) ;;
        esac
        [[ ${counts[index]} == - ]] || checks=$((checks + counts[index]))
    done
    for log in ${failed_logs[@]+"${failed_logs[@]}"}; do
        printf '\n'
        heading "LỖI  /  ${log##*/}" ─
        cat -- "$log" >&2
    done
    summary="$passed đạt"
    ((failed == 0)) || summary+=", $failed lỗi"
    ((skipped == 0)) || summary+=", $skipped bỏ qua"
    printf '\n'
    heading 'TỔNG KẾT' ─
    field 'Số nhóm' "$summary"
    field 'Số ca' "$checks đạt"
    field Log "$log_dir"
    printf '\n'
    rule ━ "$width"
    printf '\n'
    exit "$status"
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
