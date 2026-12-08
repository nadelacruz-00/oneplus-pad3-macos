<!-- 按 CONTRIBUTING.md 填写对应小节；不适用项写“无 / N/A（附一句原因）”，提交前删除 HTML 注释提示。
Fill in every section per CONTRIBUTING.en.md; write "N/A (one-line reason)" where inapplicable, and remove HTML comments before submitting. -->

设计 issue / Design issue: <!-- 关联 RFC 链接（如 #123）；若单模块非测试净改动 <= 300 行且不涉及安全/ABI 边界，写“不适用（单模块内部修复/优化，无边界变更）” / Link (#123), or "N/A (single-module change <= 300 non-test LOC, no ABI/security boundary change)" -->

## 现象与根因 / Symptom and root cause

<!-- 1. 用户可感问题或缺陷实证（实测指标、错误码、日志、寄存器读数或明确源码行）；
     2. 权威行为参照（linux-sm8750 文件:行@commit、硬件规范条款，或真 Mac 原版组件行为/ABI）；
     3. 系统首次偏离参照的精确位置与所属模块。
     1. Concrete symptom/user loss with evidence; 2. Authoritative Linux/hardware or stock macOS reference; 3. Exact first point of divergence in the owning module. -->

## 改动 / Change

<!-- 1. 修改的模块与核心机制（说明为何是最小单路径实现：无多余开关/盲延时/兼容分支，同一根因的其他位置已一并核查）；
     2. 若涉及跨线程/中断状态、DMA/SMMU 生命周期或新增硬件常数，简要说明锁序、释放边界与常数出处。
     1. Owning module & minimal single-path mechanism (same-cause sites checked; no extra flags/unsourced delays); 2. Locking/DMA lifetime and constant sources if applicable. -->

## 自审 / Self-review

<!-- 按变更规模分级填写（保持高信噪比，勿堆砌冗余表格）：
     • 轻量改动（单模块、<= 100 行非测试代码、无新开关/并发锁/ABI 变更）：粘贴 `tools/pr-check` 结果（0 FAIL），并逐条确认：[常数出处 / 零多余开关 / 并发与内存安全 / 既有代码无重叠]。
     • 中大型或状态机/跨模块改动（> 100 行，或含新增定时常数、跨线程同步、DMA、安全边界）：运行 `tools/pr-check --review --pr-body <file>` 交独立新会话对抗审查，贴入精炼后的 T1–T6 核查表与最终结论（ACCEPT）。
     Tiered self-review:
     • Tier 1 (single-module, <= 100 non-test LOC, no new flags/locks/ABI): `tools/pr-check` output (0 FAIL) + concise checklist of constant sources, single-path invariant, memory/thread safety, and overlap check.
     • Tier 2 (> 100 non-test LOC, cross-module, concurrency/DMA/timers/security): fresh-session `tools/pr-check --review` T1–T6 audit table and ACCEPT verdict. -->

## 验证 / Validation

<!-- 与问题来路匹配的实证：
     • 宿主机测试：运行的具体测试目标（ASan/UBSan），确认新增测试在修改前代码上必败、修改后全过；
     • 构建与实机验证（如已执行）：构建命令、测试场景与结果；性能/功耗改动提供同一条件下 [修改前 / 修改后 / 同机 Ubuntu 参照] 三组数据；
     • 未覆盖边界：明确说明本次未测试的范围（如“仅宿主机契约单测，未在真机执行休眠回归”）。
     Matched validation: ASan/UBSan host tests (failing pre-fix, passing post-fix); build/on-device results ([Before / After / Ubuntu] triad for perf/power); explicitly state untested scope. -->

## AI 协助 / AI assistance

<!-- 使用的 AI 工具、模型名称及具体协助范围（须与 git commit 中的 Co-Authored-By 尾注严格一致）；未使用写“无 / None”。
     AI tools/models used and scope, matching commit `Co-Authored-By:` trailers; or "None". -->

## 来源与许可 / Sources and licensing

<!-- 是否导入第三方源码或原厂固件（若是，列出来源仓库@commit、原作者、SPDX 许可证及 NOTICE / pins/ 更新；若为原创实现，写“无外部导入，原创代码采用 <SPDX>”）。
     Imported code/firmware provenance, licence, and NOTICE/pins updates; or "None (original code under <SPDX>)". -->
