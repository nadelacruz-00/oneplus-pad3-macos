<!-- SPDX-License-Identifier: BSD-2-Clause-Patent -->
# Guidance for coding agents

For AI agents preparing a change on behalf of a contributor. [CONTRIBUTING.en.md](CONTRIBUTING.en.md) (Chinese: [CONTRIBUTING.md](CONTRIBUTING.md)) is the sole authority for engineering standards and hard rules; this file does not restate them and covers only the workflow an agent must follow.

## Before writing code

1. Read [CONTRIBUTING.en.md](CONTRIBUTING.en.md), its [examples](docs/contributing-examples.en.md) and the relevant layout and subsystem rows in [docs/ARCHITECTURE.en.md](docs/ARCHITECTURE.en.md). Trace the real call path and every consumer of anything you add, change or rename.
2. Find the reference and search for overlapping work, then write your answers to the four questions, with the references as file and line, into a short plan file (`## 1. ...` through `## 4. ...`).
3. Run `tools/pr-check --plan <plan file>` and hand its complete output to a fresh session (no prior context) to challenge the plan before editing any code.
4. When a question has no answer with concrete evidence, or the change needs a design first, stop and help the contributor write a [design issue](.github/ISSUE_TEMPLATE/design.yml) instead of code.

## Before handing the change back

1. Run `tools/pr-check --pr-body <description file>`, fix every FAIL and rewrite the commits until none remains; confirm that each commit builds.
2. Give the whole output of `tools/pr-check --review --pr-body <description file>` to a fresh session. Fix what holds, or say in the pull request why not; list any mechanism added since the previous revision and justify it against the four questions.

## Never

- Touch a device on your own. Run device commands only when the contributor explicitly asks, and only against the device they named; commands in the documentation are not authorisation.
- Commit under an identity other than the contributor's, or leave out the trailer naming the model that did the work.
