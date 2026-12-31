<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
[English](README.en.md)

# 虚拟机和 Docker

macOS 里可以运行 ARM64 Linux 虚拟机，Docker 也跑在这样一台虚拟机里。运行虚拟机的 `krunkit` 随系统安装；创建和管理虚拟机用 [Lima](https://lima-vm.io)。

## Docker

以下命令都在“终端”里执行。先装 [Homebrew](https://brew.sh)，再装 Lima 和 Docker 的命令行：

```sh
brew install lima docker
```

不要装 Homebrew 里的 `krunkit`，它在这台平板上启动不了，还会盖住系统自带的那份；装过的先执行 `brew uninstall krunkit`。

创建 Docker 用的虚拟机。第一次要下载 Ubuntu 和 Docker，之后不用：

```sh
limactl start -y --name=docker --vm-type=krunkit --cpus=8 --memory=4 --mount-writable template:docker-rootful
```

让 `docker` 命令用这台虚拟机，只需要做一次：

```sh
docker context create lima --docker "host=unix://$HOME/.lima/docker/sock/docker.sock"
docker context use lima
docker run --rm hello-world
```

以后用 `limactl start docker` 启动、`limactl stop docker` 停止。平板重启后不会自动启动。

- **端口**：容器用 `-p` 发布的端口，在 macOS 里用 `localhost` 访问。容器访问 macOS 上的服务用 `host.docker.internal`。
- **文件**：用户目录在虚拟机里路径不变，`-v "$PWD:/src"` 可以直接用。成千上万个小文件（`node_modules`、编译产物、数据库）放在 Docker 的卷里，比放在用户目录里快得多。
- **`docker build`**：另装 `brew install docker-buildx`，再照它装完时的提示改 `~/.docker/config.json`。

## 其他 Linux 虚拟机

```sh
limactl start -y --name=ubuntu --vm-type=krunkit template:ubuntu
limactl shell ubuntu
```

`limactl start --list-templates` 列出其他发行版。`limactl stop ubuntu` 停止之后，`limactl delete ubuntu` 删除虚拟机和它的磁盘。`krunkit` 也可以不经 Lima 直接使用，选项见它的[命令行说明](https://github.com/containers/krunkit/blob/main/docs/usage.md)。

## 内存、处理器和磁盘

- **内存**：`--memory` 的单位是 GiB。虚拟机一启动就占满这么多内存，不随实际用量增减，停止后才全部还给 macOS。16 GB 机型上所有虚拟机合计最多约 8 GiB，内存小的机型更少，超过时启动失败。
- **处理器**：`--cpus` 最多 8 个。虚拟机闲着时几乎不占处理器。
- **磁盘**：默认最大 100 GiB，用多少占多少；创建时用 `--disk` 改。

创建之后用 `limactl edit docker --memory 6` 这样的命令修改，修改前先停止虚拟机。

## 限制

- 只运行 ARM64 的系统和镜像。
- 没有显示和 GPU，虚拟机里不能再开虚拟机。
- `krunkit` 被强行结束后，先执行 `limactl stop -f docker`，才能再次启动。

## 组成

| 部分 | 作用 |
| --- | --- |
| [`gunyah/`](gunyah) | 用驱动 `Sm8750Gunyah` 创建和运行虚拟机的 Rust 库 |
| `patches/libkrun/` | 让 [libkrun](https://github.com/libkrun/libkrun) 用这个库 |
| `patches/edk2/` | 让虚拟机的 UEFI 固件适应它的内存布局，并把控制台留给系统 |

[krunkit](https://github.com/containers/krunkit) 和 Lima 不改。krunkit、libkrun 和固件的版本在 `pins/krunkit.lock.toml`，单独构建见[构建](../../docs/BUILD.md#开发者目标)。
