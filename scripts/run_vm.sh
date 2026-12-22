#!/usr/bin/env bash
# Run the mounted comparison and every test suite inside a throwaway QEMU guest,
# so nothing on the host needs root. All VM state lives in .vm/, which
# `make clean` does not touch.
set -euo pipefail
export LC_ALL=C

die() {
    printf 'run_vm: %s\n' "$*" >&2
    exit 1
}

[[ $# == 1 || ( $# == 2 && $2 == --probe-delalloc ) ]] ||
    die "usage: $0 <fixture-directory> [--probe-delalloc]"
cd -- "$(dirname -- "$(realpath -e -- "${BASH_SOURCE[0]}")")/.."
fixtures=$(realpath -e -- "$1")
[[ $fixtures == "$PWD/fixtures/"* ]] || die "fixture directory must be under fixtures/: $1"
name=${fixtures#"$PWD/"}
probe=${2:-}

vm=.vm
root=$vm/root
mkdir -p -- "$vm/modules" "$vm/runs"

# Reuse a kernel saved in .vm/. Otherwise take the running one, if readable.
kernel=$(find "$vm" -maxdepth 1 -name 'vmlinuz-*' -print -quit)
if [[ -z $kernel ]]; then
    kernel=$vm/vmlinuz-$(uname -r)
    cp -- "/boot/vmlinuz-$(uname -r)" "$kernel" ||
        die "copy a readable kernel to $kernel, for example with sudo install -m 0644"
fi
release=${kernel##*/vmlinuz-}
for module in fs/netfs/netfs net/9p/9pnet fs/9p/9p net/9p/9pnet_virtio; do
    target=$vm/modules/${module##*/}.ko
    [[ -f $target ]] || zstd -qdc "/lib/modules/$release/kernel/$module.ko.zst" >"$target"
done

for mode in release debug; do
    for binary in test_report test_fiemap test_image extinspect; do
        [[ -x build/$mode/$binary ]] || die "missing build/$mode/$binary (run make test and make DEBUG=1 test first)"
    done
done

# Rebuild the guest root from host binaries on every run.
rm -rf -- "$root"
mkdir -p "$root"/{usr/bin,usr/sbin,usr/lib/locale,proc,sys,dev,tmp,lab,modules}
chmod 1777 "$root/tmp"
ln -s usr/bin "$root/bin"
ln -s usr/sbin "$root/sbin"
cp "$vm"/modules/*.ko "$root/modules/"
cp -a /usr/lib/locale/C.utf8 "$root/usr/lib/locale/"

copy_libraries() {
    local library
    while read -r library; do
        install -D -m 0755 "$library" "$root$library"
    done < <(ldd "$1" 2>/dev/null | awk '{for (i=1;i<=NF;++i) if ($i ~ /^\//) {print $i; break}}')
}

stat_tool=stat
if command -v gnustat >/dev/null; then stat_tool=gnustat; fi
declare -A sources=()
for tool in busybox bash awk cat chmod cmp cp dd debugfs diff dirname dumpe2fs e2fsck filefrag find grep \
    head ln mkdir mkfifo mktemp mount od realpath rm rmdir sed sha256sum "$stat_tool" stat tail timeout tr \
    truncate umount uname wc; do
    # Take system binaries only, never a wrapper from the caller's PATH.
    source=$(PATH=/usr/bin:/usr/sbin command -v "$tool") || die "missing host tool: $tool"
    [[ ! -e $root$source ]] || continue
    # Multi-call binaries share one inode. Hard links keep the image small.
    identity=$("$stat_tool" -Lc '%d:%i' "$source")
    if [[ -n ${sources[$identity]:-} ]]; then
        ln -- "${sources[$identity]}" "$root$source"
    else
        install -D -m 0755 "$source" "$root$source"
        sources[$identity]=$root$source
        copy_libraries "$source"
    fi
done
ln -s busybox "$root/usr/bin/sh"
copy_libraries build/debug/extinspect

cat >"$root/init" <<GUEST
#!/bin/sh
export PATH=/usr/bin:/usr/sbin LC_ALL=C TZ=UTC0
fixtures=$(printf '%q' "$name")
probe=$probe
GUEST
cat >>"$root/init" <<'GUEST'
suites() {
    bash scripts/run_tests.sh "build/$1/test_report" "build/$1/test_fiemap" "build/$1/test_image" \
        "build/$1/extinspect" "$fixtures" "build/$1" >"guest-$1.log" 2>&1
}
run() {
    mount -t proc proc /proc && mount -t sysfs sys /sys && mount -t devtmpfs devtmpfs /dev &&
        mkdir -p /dev/pts && mount -t devpts devpts /dev/pts && ln -s /proc/self/fd /dev/fd || return 1
    for module in netfs 9pnet 9p 9pnet_virtio; do
        busybox insmod "/modules/$module.ko" || return 1
    done
    mount -t 9p -o trans=virtio,version=9p2000.L,msize=262144 workspace /lab && cd /lab || return 1
    printf 'Guest kernel: '
    uname -r
    result=0
    # The three jobs write to separate files and only read the images.
    bash scripts/check_live.sh "$fixtures" build/release/extinspect $probe >live.log 2>&1 & live=$!
    suites release & release=$!
    suites debug & debug=$!
    wait $live || result=1
    wait $release || result=1
    wait $debug || result=1
    tail -4 live.log
    for variant in release debug; do
        tail -14 "guest-$variant.log"
        if grep -iE 'command not found|sanitizer:|runtime error:|FAIL:' "build/$variant"/test-logs.*/*.log; then result=1; fi
    done
    sha256sum -c sha256-before.txt || result=1
    busybox sync
    return "$result"
}
if run; then echo 'VM RESULT PASS'; else echo 'VM RESULT FAIL'; fi
busybox poweroff -f
GUEST
chmod 755 "$root/init"
(cd "$root" && find . -print0 | cpio --quiet -o -0 -H newc) | gzip -1 >"$vm/initramfs.cpio.gz"

# The guest only sees copies.
share=$(mktemp -d "$vm/runs/$(date +%Y%m%d-%H%M%S).XXXXXX")
mkdir -p -- "$share"/build/{release,debug} "$share/$name"
cp -a scripts tests "$share/"
for image in "$name"/ext{3,4}.img; do
    test -f "$image" && [[ ! -L $image ]] || die "expected a regular image file: $image"
    cp --sparse=always -- "$image" "$share/$name/"
done
for mode in release debug; do
    cp build/"$mode"/{test_report,test_fiemap,test_image,extinspect} "$share/build/$mode/"
done
sha256sum "$name"/ext{3,4}.img >"$share/sha256-before.txt"
sha256sum Makefile scripts/* tests/* src/* build/{release,debug}/{test_report,test_fiemap,test_image,extinspect} \
    >"$share/source-sha256.txt"

timeout 900 qemu-system-x86_64 -machine accel=kvm:tcg -cpu max -m 1024 -smp 4 -nographic -no-reboot -nic none \
    -kernel "$kernel" -initrd "$vm/initramfs.cpio.gz" -append 'console=ttyS0 quiet panic=-1' \
    -virtfs local,path="$share",mount_tag=workspace,security_model=none,id=work \
    2>&1 | tee "$share/guest-console.log"
sha256sum -c "$share/sha256-before.txt"
printf 'VM logs in %s\n' "$share"
grep -q 'VM RESULT PASS' "$share/guest-console.log"
