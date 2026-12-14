# SPDX-License-Identifier: BSD-2-Clause-Patent
# Runs in the Data volume of the system disk, mounted read-write as the working directory (apfs_vm.volume_job), with Apple's
# OS image at /in/os and the overlay archive at $overlay. SEED_USER and SEED_TEMPLATES are exported.
template=/in/os/System/Library/Templates/Data
test -d "$template/private/var"
/usr/bin/tar -C "$template" -cpf - . | /usr/bin/tar -xpf -
# Every firmlink of the System volume (its /usr/share/firmlinks: source path, tab, path in the Data volume) has its target.
tab=$(printf '\t')
while IFS="$tab" read -r source target; do
    if test -e "/in/os$source"; then mkdir -p "$target"; fi
done < /in/os/usr/share/firmlinks
for path in tmp log run vm folders db/dslocal/nodes/Default; do mkdir -p "private/var/$path"; done
mkdir -p private/tmp
chmod 1777 private/var/tmp private/tmp Volumes
if test -n "$SEED_USER"; then
    home="Users/$SEED_USER"
    mkdir -p "$home/Library/Preferences"
    # Apple's localized user template for the seeded language; English.lproj when there is none.
    localized=English.lproj
    for part in ${SEED_TEMPLATES:-}; do
        if test -d "$template/Library/User Template/$part"; then localized=$part; break; fi
    done
    for part in Non_localized "$localized"; do
        source="$template/Library/User Template/$part"
        if test -d "$source"; then
            /usr/bin/tar -C "$source" -cpf - . | /usr/bin/tar -C "$home" -xpf -
        fi
    done
fi
/usr/bin/tar -xpf "$overlay"
if test -n "$SEED_USER"; then
    chown -R 501:20 "$home"
    chmod 750 "$home"
fi
