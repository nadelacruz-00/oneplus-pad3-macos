<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Kernel

[中文](README.md)

macOS runs on XNU. This directory holds the changes that let XNU boot on
Snapdragon 8 Elite (SM8750) boards, as a patch series on top of the XNU
source Apple publishes. Device drivers are separate kernel extensions and
live in [`../drivers`](../drivers).

## Layout

```
patches/<xnu version>/
  series        the order in which patches apply
  local/        changes that first appeared in this project
  droidvm/ veil/ sm8750/
                patches imported from other repositories
config/         kernel configuration fragments
```

Imported patches keep their original author, date and message, and carry an
`Origin:` line naming the repository and commit they came from. The pinned
XNU revision is recorded in [`../pins/kernel.lock.toml`](../pins/kernel.lock.toml)
and the import origins in [`NOTICE`](../NOTICE).

## Working on the kernel

`tools/xnu-tree sync <dir>` creates a Git checkout of the pinned XNU revision
with one commit per patch. Make changes there, commit them, then
`tools/xnu-tree export <dir>` writes the commits back as the patch series.
The series in this directory is the authority; the checkout is disposable.

The patches are derived from XNU and are licensed under APSL-2.0.

## Pinned imports

The `series` file lists the complete sequence. The patches under `droidvm/`,
`veil/` and `sm8750/` are taken unchanged from upstream, preserving their
contents and attribution, including obsolete upstream build files. Upstream
mailboxes without an email keep the author name with a placeholder address, a
plain diff gains its author, date and subject, and every imported patch carries
an `Origin:` line naming the original file.

Use `--reference <git-dir>` to fetch the pinned Apple revision from an
existing checkout. Imported patches stay fixed during export; add subsequent
changes as local commits. Imported patches that this project rewrote and merged
are in `local/`, with an `Origin:` line for each source.
