<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[中文](README.md)

# Virtual machines and Docker

ARM64 Linux virtual machines run in macOS, and Docker runs in one of them. `krunkit`, which runs them, is installed with the system; [Lima](https://lima-vm.io) creates and manages them.

## Docker

Run these commands in Terminal. Install [Homebrew](https://brew.sh) first, then Lima and Docker's command line:

```sh
brew install lima docker
```

Do not install Homebrew's `krunkit`: it does not start on this tablet, and it hides the system's own. If you have it, run `brew uninstall krunkit` first.

Create the virtual machine for Docker. The first time it downloads Ubuntu and Docker, later starts do not:

```sh
limactl start -y --name=docker --vm-type=krunkit --cpus=8 --memory=4 --mount-writable template:docker-rootful
```

Point the `docker` command at it, once:

```sh
docker context create lima --docker "host=unix://$HOME/.lima/docker/sock/docker.sock"
docker context use lima
docker run --rm hello-world
```

From then on `limactl start docker` starts it and `limactl stop docker` stops it. It does not start by itself after the tablet restarts.

- **Ports**: a port that a container publishes with `-p` is at `localhost` in macOS. Containers reach services on macOS as `host.docker.internal`.
- **Files**: your home folder has the same path in the virtual machine, so `-v "$PWD:/src"` just works. Thousands of small files (`node_modules`, build output, databases) are much faster in a Docker volume than in your home folder.
- **`docker build`**: also run `brew install docker-buildx`, then change `~/.docker/config.json` as it tells you when it is installed.

## Other Linux virtual machines

```sh
limactl start -y --name=ubuntu --vm-type=krunkit template:ubuntu
limactl shell ubuntu
```

`limactl start --list-templates` lists other distributions. After `limactl stop ubuntu`, `limactl delete ubuntu` deletes the virtual machine with its disk. `krunkit` can also be used without Lima; its options are in its [command line guide](https://github.com/containers/krunkit/blob/main/docs/usage.md).

## Memory, processors and disks

- **Memory**: `--memory` is in GiB. The virtual machine takes all of it as soon as it starts, whatever it really uses, and gives it back to macOS only when it stops. On 16 GB models all virtual machines together get about 8 GiB at most, on models with less memory less; beyond that they fail to start.
- **Processors**: `--cpus` is 8 at most. An idle virtual machine takes almost no processor time.
- **Disks**: 100 GiB at most by default, and only what is used takes space; `--disk` sets another size when the virtual machine is created.

To change them later, stop the virtual machine and run a command such as `limactl edit docker --memory 6`.

## Limits

- Only ARM64 systems and images run.
- There is no display and no GPU, and no virtual machines inside a virtual machine.
- After `krunkit` was killed, run `limactl stop -f docker` before you start it again.

## Parts

| Part | What it does |
| --- | --- |
| [`gunyah/`](gunyah) | A Rust library that creates and runs virtual machines through the driver `Sm8750Gunyah` |
| `patches/libkrun/` | Makes [libkrun](https://github.com/libkrun/libkrun) use this library |
| `patches/edk2/` | Fits the virtual machine's UEFI firmware to its memory layout and leaves the console to the system |

[krunkit](https://github.com/containers/krunkit) and Lima are unchanged. The versions of krunkit, libkrun and the firmware are in `pins/krunkit.lock.toml`; to build them alone, see [Building](../../docs/BUILD.en.md#developer-targets).
