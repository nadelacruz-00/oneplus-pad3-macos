# SPDX-License-Identifier: BSD-2-Clause-Patent
# Runs in a volume of the system disk's main container, mounted read-write as the working directory (apfs_vm.volume_job), with
# the OS cryptex at /in/os. PART=preboot (the Preboot volume, the App cryptex at /in/app): the App cryptex goes to
# Cryptexes/App and the OS cryptex to Cryptexes/OS, where Apple's /System/Cryptexes/OS link points; with IN_SYSTEM=1
# Cryptexes/OS is instead a link to the System volume's root, and PART=system (the System volume) lays the OS cryptex there.
os_cryptex() {
    # The native arm64e installation does not use the x86 or Rosetta caches.
    /usr/bin/tar -C /in/os --exclude='./System/Library/dyld/dyld_shared_cache_x86_64*' \
        --exclude='./System/Library/dyld/aot_shared_cache*' -cpf - . | /usr/bin/tar -C "$1" -xpf -
    ls -lh "$1/System/Library/dyld/"
}
case "$PART" in
preboot)
    mkdir -p Cryptexes/App
    /usr/bin/tar -C /in/app -cpf - . | /usr/bin/tar -C Cryptexes/App -xpf -
    if [ "$IN_SYSTEM" = 1 ]; then
        ln -s / Cryptexes/OS
    else
        mkdir -p Cryptexes/OS
        os_cryptex Cryptexes/OS
    fi
    ;;
system)
    os_cryptex .
    ;;
*)
    exit 1
    ;;
esac
du -sh .
