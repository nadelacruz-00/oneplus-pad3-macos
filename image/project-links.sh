#!/bin/sh
# SPDX-License-Identifier: BSD-2-Clause-Patent
# Shared Data directories (/usr/local/bin, /Applications, ...) hold only links to the project image, which a new boot bundle
# replaces as a whole; keep them to the image's list (OLD<tab>NEW, paths without the leading slash).
set -u
list=${1:-/opt/erhai/share/relocated}
root=${2:-}
tab=$(printf '\t')
while IFS="$tab" read -r old new; do
    [ -n "$old" ] && [ -n "$new" ] || continue
    if [ "$(/usr/bin/readlink "$root/$old" 2>/dev/null)" != "/$new" ]; then
        /bin/mkdir -p "$root/$(/usr/bin/dirname "$old")" && /bin/ln -sfn "/$new" "$root/$old" &&
            printf 'project-links: /%s -> /%s\n' "$old" "$new"
    fi
done < "$list"
# A link to a program that a newer image no longer has.
for entry in "$root"/usr/local/bin/* "$root"/Applications/*; do
    [ -L "$entry" ] || continue
    target=$(/usr/bin/readlink "$entry")
    case $target in
    /opt/erhai/*) [ -e "$root$target" ] || { /bin/rm -f "$entry"; printf 'project-links: removed %s\n' "$entry"; } ;;
    esac
done
