#!/bin/sh
# Only for the pinned native NetBSD VM, whose base image may omit X11.
set -eu
[ "$(uname -s)" = NetBSD ] && [ "$(uname -r)" = 10.2 ] || {
    echo "X11 sets must match the NetBSD 10.2 VM" >&2; exit 1;
}
[ "$(id -u)" = 0 ] || { echo "Install native NetBSD X11 sets as root" >&2; exit 1; }
url=https://wwwcdn.netbsd.org/pub/NetBSD/NetBSD-10.2/amd64/binary/sets
cache="$(pwd -P)/.netbsd-xsets"
mkdir -p "$cache"
cd "$cache"
# Refresh the published SHA512 manifest and verify every restored archive.
ftp -o SHA512.tmp "$url/SHA512"
mv SHA512.tmp SHA512
for set in xbase xcomp xetc xfont; do
    file="$set.tar.xz"
    expected=$(awk -v name="($file)" '$1 == "SHA512" && $2 == name {print $4}' SHA512)
    [ "${#expected}" -eq 128 ] || { echo "Missing checksum for $file" >&2; exit 1; }
    actual=$(openssl dgst -sha512 "$file" 2>/dev/null | awk '{print $NF}' || true)
    if [ "$actual" != "$expected" ]; then
        rm -f "$file" "$file.tmp"
        ftp -o "$file.tmp" "$url/$file"
        mv "$file.tmp" "$file"
    fi
    actual=$(openssl dgst -sha512 "$file" | awk '{print $NF}')
    [ "$actual" = "$expected" ] || { echo "Checksum mismatch: $file" >&2; exit 1; }
    tar -xJpf "$file" -C /
done
test -f /usr/X11R7/include/X11/Xlib.h
