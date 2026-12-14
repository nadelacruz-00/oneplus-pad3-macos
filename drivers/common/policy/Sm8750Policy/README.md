Sm8750Policy: piano's laptop-class policy for native macOS 27 (backlog B2 and B5), so that the drivers stay mechanisms. It owns no
hardware. It reads what ErhaiKeyboard (cover hall, attach, gpio95), Sm8750Power (the power source), NativeGopDisplay (display power),
the kernel (k27 0062's system sleep and wake mask) and a userland agent (macOS Low Power Mode) publish, decides with Policy.h, and
tells IOPMrootDomain (clamshell, clamshell sleep, AC adaptor, sleep now, user active), Sm8750Thermal (its profile) and Sm8750Gpu (the
GPU ceiling) through their public calls. Inert without the boot argument sm8750-policy (1: decisions logged, 2: act; the cover only
with sm8750-policy-lid=1). The page is docs/policy.md; provenance in UPSTREAM. Build: tooling/k27/build-native-sm8750-policy.sh (host
tests, then the objects); it is in configs/k27-native-kexts.txt.

| File | What |
|---|---|
| `Sm8750Policy.cpp` | the IOService on IOPlatformExpertDevice: inputs, the thread, actions, platform functions, `machdep.sm8750_policy*` |
| `Policy.h` | portable: the rules, the order of the root domain's notifications, the GPU ceiling: client 1 of Sm8750Gpu's slots, or the slot shared with Sm8750Thermal when Sm8750Gpu has none |
| `tests/policy_host.cpp` | host tests (every cover x power x display x Low Power Mode x sleep combination, the sequences, the profile through Sm8750Thermal's `Governor.h` to its CPU caps) |

The userland half (Low Power Mode, the lock on a cover closed on power): `tooling/native/sm8750-policy-agent/`.

Status (2026-11-11): built, host-tested, linked into the KC (kernels 0059 and 0062); not run on the tablet. 2026-11-12: no timer in
the normal case: NativeGopDisplay's display power is listened to (its `sm8750-display-power-messages`), the 5 s tick is only the
fallback for a NativeGopDisplay without messages (logged once) and `sm8750-policy-display-tick=1`.
