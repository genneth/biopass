#!/usr/bin/env bash
# Source0 tarball for biopass.spec: git archive of HEAD with git-lfs payloads
# substituted for their pointer files. Run inside the dev toolbox (needs git-lfs):
#   toolbox run -c dev packaging/fedora/make-tarball.sh [outdir]
set -euo pipefail
root=$(git rev-parse --show-toplevel)
cd "$root"
commit=$(git rev-parse HEAD)
short=${commit:0:7}
cdate=$(git show -s --format=%cd --date=format:%Y%m%d HEAD)
prefix="biopass-${short}"
out="${1:-$HOME/rpmbuild/SOURCES}"
mkdir -p "$out"
tmp=$(mktemp -d)
trap 'rm -rf "$tmp"' EXIT
git archive --format=tar --prefix="${prefix}/" HEAD | tar -x -C "$tmp"
git lfs ls-files -n | while read -r f; do
    cp --no-preserve=mode "$root/$f" "$tmp/$prefix/$f"
    if [ "$(stat -c%s "$tmp/$prefix/$f")" -lt 1024 ]; then
        echo "error: $f looks like an LFS pointer, not a payload (run 'git lfs checkout')" >&2
        exit 1
    fi
done
tar -C "$tmp" -czf "$out/${prefix}.tar.gz" "$prefix"
echo "wrote: $out/${prefix}.tar.gz"
echo "spec:  %global commit     $commit"
echo "spec:  %global commitdate $cdate"
