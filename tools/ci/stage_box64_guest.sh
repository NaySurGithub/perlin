#!/bin/sh
# Stage the minimal x86-64 C++/unwinding runtime from installed, apt-verified
# Debian/Ubuntu cross packages. Keep the matching copyright/source metadata.
# No foreign architecture registration or copying glibc/OpenSSL is needed.
set -eu
out=$1
mkdir -p "$out/guest-libs" "$out/licenses"
: > "$out/licenses/guest-packages.txt"
for spec in 'libstdc++6-amd64-cross:libstdc++.so.6' 'libgcc-s1-amd64-cross:libgcc_s.so.1'; do
    package=${spec%%:*}
    soname=${spec#*:}
    src=$(dpkg-query -L "$package" | awk -v name="/$soname" 'length($0)>=length(name) && substr($0,length($0)-length(name)+1)==name { print; exit }')
    test -n "$src" && test -f "$src"
    # Dereference the SONAME symlink so the ZIP is self-contained.
    cp -L "$src" "$out/guest-libs/$soname"
    LC_ALL=C readelf -h "$out/guest-libs/$soname" | grep -q 'Advanced Micro Devices X86-64'
    copyright="/usr/share/doc/$package/copyright"
    test -s "$copyright"
    cp -L "$copyright" "$out/licenses/$package-copyright.txt"
    # Exact versions and corresponding source-package pages, not a generic
    # assertion that the guest libraries are covered by Box64's MIT license.
    source=$(dpkg-query -W -f='${source:Package}' "$package")
    version=$(dpkg-query -W -f='${source:Version}' "$package")
    dpkg-query -W -f='Binary: ${binary:Package}\nVersion: ${Version}\nSource: ${source:Package} (${source:Version})\n' "$package" >> "$out/licenses/guest-packages.txt"
    . /etc/os-release
    case "$ID" in
        ubuntu) printf 'Source distribution: https://launchpad.net/ubuntu/+source/%s/%s\n' "$source" "$version" ;;
        debian) printf 'Source distribution: https://sources.debian.org/src/%s/%s/\n' "$source" "$version" ;;
        *) printf 'Source distribution: consult the distribution package archive for this exact source version.\n' ;;
    esac >> "$out/licenses/guest-packages.txt"
    # GCC cross source packages contain the distro cross-build recipe; the
    # actual compiler/runtime source is the matching native GCC source package.
    major=$(printf '%s' "$source" | sed -n 's/^gcc-\([0-9][0-9]*\)-cross.*$/\1/p')
    gcc_version=$(dpkg-query -W -f='${Version}' "$package" | sed 's/cross[0-9][0-9]*$//')
    if [ -n "$major" ] && [ "$ID" = ubuntu ]; then
        printf 'GCC runtime source: https://launchpad.net/ubuntu/+source/gcc-%s/%s\n' "$major" "$gcc_version" >> "$out/licenses/guest-packages.txt"
    elif [ -n "$major" ] && [ "$ID" = debian ]; then
        printf 'GCC runtime source: https://sources.debian.org/src/gcc-%s/%s/\n' "$major" "$gcc_version" >> "$out/licenses/guest-packages.txt"
    fi
    printf '\n' >> "$out/licenses/guest-packages.txt"
done
# The distribution copyright files may refer to these common license texts.
for license in GPL-2 GPL-3 LGPL-2.1 LGPL-3 GFDL-1.2 GFDL-1.3; do
    if [ -f "/usr/share/common-licenses/$license" ]; then
        cp -L "/usr/share/common-licenses/$license" "$out/licenses/$license.txt"
    fi
done
