<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Contributing

[中文](CONTRIBUTING.md)

Every rule a machine can judge is in `tools/pr-check`: run it before you submit. CI runs the same one on every pull request, marks each problem on its line and says how to fix it. This page has only what takes judgement.

## Purpose

This project makes this tablet look like a Mac to macOS while using the hardware's own capabilities in full. Every change removes one gap between our system and a reference. There are two:

- **macOS behaviour**: a real Mac running the same macOS version — the path stock components take, the inputs they read and the responses they expect.
- **Hardware behaviour**: the hardware's specifications and ratings, read through this tablet's Linux drivers, device tree and vendor source. Vendor policies and Android's software restrictions are not references; keep only limits required by hardware ratings, regulations or preventing irreversible damage.

Where the reference does not apply, show the evidence and the change is reviewed on its merits. Every change first answers four questions:

1. **What is the gap, and is it worth closing?** What users lose, with evidence. If no loss can be named, do not make the change. The result works end to end; when a prerequisite is missing, the prerequisite is the work.
2. **Where does the gap begin?** The first point where our system departs from the reference, in the module that owns it.
3. **What is the least mechanism needed?** Take the change with the least mechanism and delete every line the fix does not need.
4. **How do we know it works?** With evidence that suits how the problem arises, see [Testing](#testing).

Without a root cause, an issue with logs, register readings or steps to reproduce helps more than a pull request.

## Before writing code

1. **Choose a problem.** Prefer the [maintainer issues](https://github.com/yzddmr6/onepluspad-2pro-macos/issues?q=is%3Aissue+is%3Aopen+author%3Ayzddmr6) whose titles begin with `[Task]`: they state the root cause, references, a proposed fix and acceptance criteria, and pull requests that fix them are reviewed first. Leave a comment and start, with no need to wait for assignment; you may join someone already on it. Open a draft pull request early so that others see the progress.
2. **Find the reference, then write the code.** Hardware: read the drivers and device tree in [linux-sm8750](https://github.com/yzddmr6/linux-sm8750) at its latest release and note the file and line of the registers, sequences, timeouts and limits you will use; the [subsystem table](docs/ARCHITECTURE.en.md#how-each-subsystem-is-implemented) names the drivers. macOS: establish which keys the stock component reads on a real Mac, which service it waits for and which call it makes, from the binary, Apple's open-source releases or a real Mac's IORegistry. Sources looked up after the code is written are often the wrong ones.
3. **Check for overlap.** Search open pull requests (drafts included) and issues, the `dev` branch, the roadmap in the README, and this repository for the register names, property keys and helpers involved ([where changes go](docs/ARCHITECTURE.en.md#repository-layout-and-where-changes-go)). Build on what is there instead of writing a second one.
4. **Agree on the design of a large change first.** When a change is large, spans several modules, widens a security or containment boundary, or leaves one of the four questions unanswered, open a [design issue](.github/ISSUE_TEMPLATE/design.yml) and wait for a maintainer's reply. `tools/pr-check --plan <file>` checks a plan and prints a prompt with which a new session can challenge it.

## Design rules

The [examples](docs/contributing-examples.en.md) show each rule with code from real pull requests.

1. **Fix where the gap begins, using the facts the system already reports.** A translation, vote, retry, guess or special case above the origin grows with every new symptom. Hardware, firmware and stock components often report directly what such code guesses. *Check:* name the reference line your change makes us match; if you cannot, ask "why" one layer further down.
2. **Every number has a source, with the source's value and meaning.** A comment names the Linux driver file and line, stock firmware, specification clause or datasheet section behind each delay, timeout, retry count, threshold and limit. A link-silence timeout is not a retry interval. A value measured once on one device, or copied from another board, is not a source. A limit below the hardware's capability states its hardware reason; board parameters hold for every memory size.
3. **One path.** Add no switch, mode, fallback or recovery state machine the reference lacks: read the deciding fact where the code can, implement the one behaviour where it is fixed, and find it out where it is unknown. Handle only failures that occur in the real system: say how each is reached, fail cleanly and report the cause.
4. **One fact, one implementation, in the module that owns it.** Board facts live in `board.toml`, code that drivers share in `drivers/common/`, and each duty in the component that owns it on a real Mac. Change the existing patch or source instead of stacking another on it, and never special-case one device in shared code.
5. **No compatibility or migration code for older versions.** An update keeps the user's data and settings; beyond that, releases promise no compatibility with each other. Correct an old state where it is produced (the image seed or the installer), and say in the "Upgrading" section of the release notes whether an incompatible change needs a reinstall of macOS only or a new installation.
6. **Tests and claims must be able to fail.** A new test fails on the code before the change or on a plausible mistake; reading a configuration value and asserting it is no test. Every sentence of the description has a line of code or a measurement behind it, and it says what was not tested.
7. **Fix the class, and do not stack fixes.** Find every place with the same root cause and fix it in the same change or list it in the pull request; once the cause is fixed, delete the delays, retries and special cases added for it. A change that needs a later commit to correct itself goes back to the root cause.

A change that makes any behaviour or metric worse is not merged until that is fixed.

## Testing

- **Host tests**: logic that can be tested on a computer comes with a host test, listed in `tests/host-tests.toml`. An intermittent problem also needs a reproducer and counts.
- **On the tablet**: test only the scenario your change affects, and state the result before and after it. You can contribute without a tablet: say that it was not tested on one. Maintainers run the full regression on batches of pull requests, with a comparison of performance and power for changes to graphics, scheduling, power or thermal control, and post the results on the pull request.
- **A claim to be faster or use less power** comes with numbers: same tool, same conditions, several runs before and after, median and range.

Testing on a device is yours to do. Nothing in this repository's documentation authorises a tool or agent to flash, wipe or reboot a device.

## Submitting and review

- One topic per pull request, based on the latest `dev` and opened against `dev`, described in the four sections of the [template](.github/pull_request_template.md). Each commit is one logical change that builds on its own, with a body that says why, and the history reads as if it was right the first time. No reformatting, renaming or refactoring outside the topic.
- Never relax a check, test, assertion, compiler warning or security policy to pass, and never change a hash without changing the input it protects. Leave no commented-out code, switches reserved for later or debug logs.
- C follows the Linux kernel coding style, other languages the file they are in. A comment says only why, or where a number comes from, in a line or two.
- Commit under your own identity. Commits an AI wrote carry `Co-Authored-By:` with the model's full name and version. Never add `Signed-off-by:`, `Tested-by:` or `Reviewed-by:` for anyone.
- For a change that touches concurrency, interrupts, DMA, power state or a security boundary, or has a hundred lines of code or more, first give the output of `tools/pr-check --review --pr-body <description file>` to a new session to find fault with it; fix what holds, and say in the pull request why the rest stays.
- Answer review with evidence or deletion. Before adding a recovery, retry or timeout, explain how the failure it guards against happens in the real system.
- What maintainers do: with the root cause and the place right and little left to finish, they finish and merge it; with the direction right and rework needed, they list every problem at once; when it is fixed in the wrong layer, or reviewing costs more than rewriting, they say why and close it. Code that carries over and evidence that helped are credited.

## Sources, data and storage

1. **Imported code** keeps its authors, dates, messages and licence, adds an `Origin:` line with the source repository and commit, and is recorded in `NOTICE` and `pins/`; an upstream tree imported whole records the repository, commit, upstream paths and licence in an `ORIGIN.toml` at its root instead, from which `tools/upstream-diff` shows and merges later upstream commits. Local changes go in separate commits. The import commit, and a commit applying this repository's existing patches unchanged to the imported tree, carry `Origin:` (the latter naming the commit and paths of the patches) and change only the tree with the `ORIGIN.toml`, the patches it replaces, and the build and registration files that follow (`NOTICE`, `pins/`, the build scripts and their tests, the host test list); their lines in the tree are not checked one by one and do not count towards the size of the change. Later local changes in these trees carry no `Origin:` and are checked in full.
2. **Stock firmware** shared by the model may go under `firmware/vendor/`, with the stock image, member path, SHA-256 and licence information.
3. **Never in commits, issues, pull requests or attachments**: Apple restore image members, kernel collections, system volumes and boot images containing them; serial numbers, wireless addresses, per-device calibration and identifiers; credentials, private keys, personal paths and session logs. Scripts that obtain such inputs locally are welcome.
4. **Storage safety.** Code that can write internal storage accepts only the macOS partitions: Apple APFS type GUID and the name `macos`. Everything else is refused at run time, and default drivers do not enable writing. Host install tools may lay out the dedicated `macos_esp` after checking its EFI type GUID and name; boot partitions are handled by the explicit coexistence install flow. The standalone host installer, after the user passes `--erase-android` explicitly and host backups are complete, may adjust userdata and the Linux/macOS partitions after it in the GPT according to the known layout, erase userdata/metadata and write boot_a; only when restoring the stock triplet may it write init_boot_a and vendor_boot_a. An installation that would take the only stock backup away may first restore the stock triplet, before it changes the partition table. To enlarge macOS, the installer on the tablet may, once the user has confirmed, shrink the file system on `linux_data` or erase userdata/metadata, write `macos_esp`, `macos_nvram` and `macos` into the space given up, and change the partition table after reading them back. Once boot_a is known to be written correctly, the installer may change the A/B attribute bits of `boot_a`'s entry in the partition table of the disk that holds it, to mark it as started successfully; no byte but those bits and the CRCs over them changes. All other partitions stay read-only.
