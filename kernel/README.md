<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# 内核

[English](README.en.md)

此目录以 Apple 公开 XNU 源码上的补丁序列提供 SM8750 原生启动支持。独立内核扩展在 [drivers](../drivers)。

## 布局

`patches/<XNU 版本>/series` 定义完整应用顺序，`local/` 存放本项目追加改动，其余子目录存放从其他仓导入的补丁，`config/` 存放配置片段。导入补丁保留作者、日期、说明及标明仓库和提交的 `Origin:`。XNU 版本见 [kernel.lock.toml](../pins/kernel.lock.toml)，导入来源见 [NOTICE](../NOTICE)。

## 修改内核

在项目根目录运行 `tools/xnu-tree sync <dir>`，生成每个补丁对应一个提交的派生 Git 树。在派生树修改、提交后，用 `tools/xnu-tree export <dir>` 导出。这里的补丁序列是权威，检出树可重新生成。XNU 衍生补丁使用 APSL-2.0。

## 导入的补丁

`series` 列出完整的顺序。`droidvm/`、`veil/`、`sm8750/` 下的补丁原样取自上游，保留内容和归属，包括旧上游构建文件；缺少邮箱的原始邮件以占位地址补全作者，普通 diff 补上作者、日期和标题，每个补丁都加了指向原始文件的 `Origin:`。导出不改导入的补丁，新增修改追加为本地提交。本项目改写并合并过的导入补丁放在 `local/`，每个来源各有一行 `Origin:`。

`--reference <git-dir>` 从现有 Git 树获取固定的 Apple 提交。
