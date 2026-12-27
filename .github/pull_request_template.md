<!-- 按 CONTRIBUTING.md 填写对应小节；不适用项写“无 / N/A（附一句原因）”，提交前删除 HTML 注释提示。
Fill in every section per CONTRIBUTING.en.md; write "N/A (one-line reason)" where inapplicable, and remove HTML comments before submitting. -->

关联 issue / Related issue: <!-- 本 PR 解决的 issue，写 Fixes #编号；没有则删除本行 / The issue this fixes, as "Fixes #N"; delete this line if none -->

设计 issue / Design issue: <!-- 关联 RFC 链接（如 #123）；若单模块非测试净改动 <= 300 行且不涉及安全/ABI 边界，写“不适用（单模块内部修复/优化，无边界变更）” / Link (#123), or "N/A (single-module change <= 300 non-test LOC, no ABI/security boundary change)" -->

## 现象与根因 / Symptom and root cause

<!-- 1. 用户可感问题或缺陷实证（实测指标、错误码、日志、寄存器读数或明确源码行）；
     2. 权威行为参照（linux-sm8750 文件:行@commit、硬件规范条款，或真 Mac 原版组件行为/ABI）；
     3. 系统首次偏离参照的精确位置与所属模块。
     1. Concrete symptom/user loss with evidence; 2. Authoritative Linux/hardware or stock macOS reference; 3. Exact first point of divergence in the owning module. -->

## 改动 / Change

<!-- 1. 修改的模块与核心机制，说明为何是最小的单一路径实现（无参照之外的开关、无出处的延时、无兼容分支）；
     2. 若涉及跨线程或中断共享状态、DMA/SMMU 生命周期或新增硬件常数，说明锁序、释放边界与常数出处；
     3. 同类排查：按根因列出同一根因的其他位置及处理（本 PR 已修 / 列出待修），以及因根因修复而删除的旧规避（延时、重试、放慢的轮询、特判）。
     1. Owning module and minimal single-path mechanism (no switch beyond the reference, no unsourced delay, no compatibility branch);
     2. Locking order, DMA/SMMU lifetime and constant sources where applicable;
     3. Same-cause sites: every other place with the same root cause and what was done (fixed here / listed), and the workarounds removed now that the cause is fixed. -->

## 自审 / Self-review

<!-- 按变更规模分级填写（保持高信噪比，勿堆砌冗余表格）：
     • 轻量改动（单模块、<= 100 行非测试代码、无新开关/并发锁/ABI 变更）：粘贴 `tools/pr-check` 结果（0 FAIL），并逐条确认：[常数出处 / 零多余开关 / 并发与内存安全 / 既有代码无重叠]。
     • 中大型或状态机/跨模块改动（> 100 行，或含新增定时常数、跨线程同步、DMA、安全边界）：运行 `tools/pr-check --review --pr-body <file>` 交独立新会话对抗审查，贴入精炼后的 T1–T6 核查表与最终结论（ACCEPT）。
     Tiered self-review:
     • Tier 1 (single-module, <= 100 non-test LOC, no new flags/locks/ABI): `tools/pr-check` output (0 FAIL) + concise checklist of constant sources, single-path invariant, memory/thread safety, and overlap check.
     • Tier 2 (> 100 non-test LOC, cross-module, concurrency/DMA/timers/security): fresh-session `tools/pr-check --review` T1–T6 audit table and ACCEPT verdict. -->

## 验证 / Validation

<!-- 按 CONTRIBUTING「回归与性能」填写：
     • 主机测试：运行的测试目标（ASan/UBSan）；新增测试在修改前的代码上失败、修改后通过；
     • 真机回归：改动涉及的场景修改前后各一次的结果，以及基本功能（开机进入桌面、触控、显示休眠与唤醒、系统睡眠与唤醒、Wi‑Fi 重连、音频播放、充电）的检查结果；
     • 性能与功耗（如适用）：指标、工具与条件；修改前 / 修改后 / 同机 Ubuntu 三组数据，有波动的指标每组至少 5 次，给出中位数与范围；相关指标未变差的数据；
     • 未覆盖范围：明确列出本次没有验证的部分。
     Per "Regression and performance" in CONTRIBUTING.en.md:
     • Host tests run (ASan/UBSan); new tests fail before the change and pass after it;
     • On-device regression: the affected scenario before and after the change, and the basic functions (boot to the desktop, touch, display sleep and wake, system sleep and wake, Wi-Fi reconnection, audio playback, charging);
     • Performance and power where applicable: metric, tool and conditions; before / after / same-tablet Ubuntu, at least five runs per set for a varying metric, median and range; related metrics shown not to regress;
     • Not covered: what this change was not verified on. -->

## AI 协助 / AI assistance

<!-- 如实写出参与的每个 AI 工具和模型：完整名称和版本以工具自己显示的为准（如 Claude Sonnet 4.5、GPT-5.2、Gemini 3 Pro），并写明各自做了什么（代码、测试、描述、自审）。用过就要写，只用于 T1–T6 自审或写描述的也算；只写厂商或产品名（“ChatGPT”“Claude”“AI”）不算。须与提交的 Co-Authored-By 尾注一致。完全没用才写“无 / None”。tools/pr-check 会核对。
     Name every AI tool and model that took part, with the full name and version the tool reports (for example Claude Sonnet 4.5, GPT-5.2, Gemini 3 Pro), and what each did (code, tests, description, self-review). Any use counts, including a model that only ran the T1–T6 self-review or drafted this description; a vendor or product name alone ("ChatGPT", "Claude", "AI") is not enough. It must agree with the commits' Co-Authored-By trailers. Write "无 / None" only if no AI was used at all; tools/pr-check checks this. -->

## 来源与许可 / Sources and licensing

<!-- 是否导入第三方源码或原厂固件（若是，列出来源仓库@commit、原作者、SPDX 许可证及 NOTICE / pins/ 更新；若为原创实现，写“无外部导入，原创代码采用 <SPDX>”）。
     Imported code/firmware provenance, licence, and NOTICE/pins updates; or "None (original code under <SPDX>)". -->
