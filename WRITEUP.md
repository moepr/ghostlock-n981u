# GhostLock (CVE-2026-43499) on SM-N981U — write-up

Target: **SM-N981U** (Galaxy Note 20 Ultra, c1q, SM8250, Linux 4.19.113-27095354, locked
bootloader, SELinux enforcing, no KASLR leak from userspace).

Goal: from a stock, unrooted, locked device to a temporary **uid 0** shell, then load a
userspace **Magisk v31.1 (patched)** stack: SELinux policy → magiskd → `su` → Zygisk →
LSPosed 2.2.3 "Activated".  Temporary root only — everything is lost on reboot (the 13-step
flow in `tmp/root/artifacts/n981u_lsposed/README.md` restores it).

This file is the map; the raw evidence (every command, every log line, every dead end) is in
`tmp/root/DO_NOT_REDERIVE.md` (A1…A844, Chinese) and `tmp/root/NEXT_SESSION.md`.

---

## 1. The bug

`rtmutex` `remove_waiter()` stack use-after-free, reachable from userspace via
`FUTEX_CMP_REQUEUE_PI`:

- When `FUTEX_CMP_REQUEUE_PI` fails with `-EDEADLK`, the rollback path calls
  `remove_waiter(lock, waiter)` with `current` instead of `waiter->task`.
- Result: `pi_blocked_on` is left dangling, pointing at the on-stack `rt_mutex_waiter`
  of a `pselect6()` syscall that has already returned.
- The `pselect6()` `fd_set` stack buffer (`nfds=320`) lands at `stack + 0x3cc8`; its offset
  `0x40` is exactly `waiter->lock`, so the syscall can fully control the freed waiter
  structure (tree/pi_tree/task/lock/prio).

Trigger rate on this device: 1/1 after fixing the `IP_ADD_MEMBERSHIP` setup (earlier 1/13
was a measurement error — the stamp never succeeded).

Relevant offsets (verified against this kernel, `tmp/root/target_c1q_419.h`):

```
task->cred = 0x7f8      task->real_cred = 0x7f0    task->pi_lock = 0x8c8
cred->uid  = 4          cred->euid = 0x14          cred->security = 0x78
rt_mutex_waiter = { tree@0, pi_tree@0x18, task@0x30, lock@0x38, prio@0x40, deadline@0x48 } (0x50)
```

Dead ends (do not redo): directly patching `cred+4` / `task->cred` is caught by Samsung RKP's
`security_integrity_current()` → panic (A760). The working route never touches cred; it writes
a kernel pointer instead.

## 2. Exploit chain (a59 route) — uid 0 shell

Ordered, all in `tmp/root/a59/` and `/data/local/tmp/gl/` on the device:

1. **KASLR leak** — `ionstack_perf_target` (perf event sampling, `cpu-clock` workload
   `getresuid`) → kernel base.
2. **Page holder** — `IONSTACK_STAGE=fops-page-hold` with `LD_PRELOAD=ionstack_preload.g49.so`
   parks the waiter page; reclaim/spray shaping (`IONSTACK_RECLAIM_*`).
3. **Write primitive** — `smg781w_hybrid_exp32` (rb-tree erase shape, `TREE_A/TREE_B`,
   `fake_lock`, `fake_task`) writes `ashmem_misc.fops` to point at the controlled page
   (fake `file_operations`).
4. **a59 taskwork route** — the fake fops' `task_work`/`splice` path runs a kernel task work
   callback that installs the **a59 server**; the server is a **bionic** ELF (glibc build
   fails: `NEEDED libc.so.6` → `LD_PRELOAD` cannot link, A764).
5. **uid 0 service** — `a59_server.so` listens on abstract socket `@smg986u1.g49`, accepts
   `a55_root_client` (`a55su` wrapper) with a nonce + expected pid and executes commands in
   uid 0 shell context (`Uid: 0 0 0 0`, `service-proof ok=1`).

`a55su` (the wrapper in `/data/local/tmp/gl/a55su`) is what later steps call.

## 3. From uid 0 to Zygisk + LSPosed — the userspace Magisk stack

Everything after uid 0 is a **userspace Magisk v31.1** (not KernelSU). Steps 3–13 of
`tmp/root/artifacts/n981u_lsposed/README.md`:

| # | Step | Command (device `/data/local/tmp/gl/`) |
|---|---|---|
| 3 | load SELinux policy | `a55su sh t9.sh` → `dd policy_mod30.bin → /sys/fs/selinux/load` (`load_rc=0`) |
| 4 | start magiskd | `a55su sh v32/redo.sh` → tmpfs `/debug_ramdisk`, bind patched magisk to `/system/bin/blkid`, `--preinit-device/--live/--post-fs-data/--service/--boot-complete`; symlinks `/system_ext/bin/{su,magisk,resetprop,magiskpolicy}`; mknod `preinit`; fix `MAGISK_VER` |
| 5 | chcon zygisk .so | `chcon u:object_r:magisk_file:s0 /data/adb/modules/zygisk_lsposed/zygisk/{arm64-v8a.so,armeabi-v7a.so}` (restorecon resets it every boot) |
| 6 | DEFEX symlink | `umount -l /debug_ramdisk/magisk; rm -f /debug_ramdisk/magisk; ln -s /system/bin/blkid /debug_ramdisk/magisk` (companion must run from a whitelisted path) |
| 7 | live policy | `sh policy_live.sh` — 5 rules, key one `allow zygote domain fd use` (zygote receives module fds) |
| 8 | kill zygote64 | new zygote loads `libzygisk.so` |
| 9 | lspd | `mount --bind lspd_fixed3 /system/bin/vdc; setsid /system/bin/vdc &` |
| 10 | RegSerial | `setsid /system/bin/app_process -Djava.class.path=regserial.jar /system/bin RegSerial &` — stub for `ServiceManager.getService("serial")` (code=2 stores lspd's binder, code=1 hands it to system_server) |
| 11 | kill zygiskd64 | then trigger an app fork (`kill com.android.systemui`) → respawn with the new monitor |
| 12 | kill system_server | new system_server asks LSPosedFramework for the bridge → RegSerial replies → lspd `sent service to bridge` |
| 13 | verify | LSPosed manager shows **已激活 2.2.3 (7982) API 102** |

The **patched Magisk v31.1** (`tmp/root/artifacts/magisk_v31_nomemfd/`) has 3 no-memfd
patches: `daemon.rs` drops the `/proc/self/exe must be in magisk tmpfs` check; `module.rs`
`use_memfd=false`; `module.rs` disables magisk bin injection (the PATH dir is not in the
DEFEX whitelist). Binary sha256 `b7cff558…`.

## 4. The exploit payload / profile (originally PhantomSU, now inside the Magisk app)

**PhantomSU is only the exploit trigger** (the app that carries the GhostLock exploit and the
`RUN_NOW` entry point). The root solution itself is the userspace Magisk above — KernelSU is
not used.

**Update (2027-01-03):** the exploit now lives inside the Magisk app (`moepr/Magisk` branch
`n981u`): `N981uExploit.kt` reads the same profile, stages the payload + helpers + gl scripts
to `/data/local/tmp/ghostlock-app` via Shizuku `newProcess`, then runs the payload command
with `LD_PRELOAD`. The PhantomSU app is **no longer needed** (uninstalled on the device, and
the one-click flow still succeeds on reboot). The PhantomSU fork `moepr/PhantomSU`
(release `v0.1-n981u`) is kept as the reference build. Inside it:

- **Profile** — `app/src/main/assets/kernel_profiles/4.19.113-27095354.conf`.
  A profile is just a set of numbers for *your* kernel: `task_struct` offsets, `cred` shape,
  symbol offsets (`init_task`, `empty_zero_page`, `root_task_group`, `selinux_enforcing`,
  `security_hook_heads`, `slide_*` loggers), `kernel_phys_load`, and the payload sha256.
  The values were derived from the device's `vmlinux` (`pahole -C task_struct`, shipped ELF
  symtab) and the exploit tree's generated `target.h`; every value in the conf carries a
  provenance comment. Per-boot values (`IONSTACK_KASLR_BASE`, fake-fops, abstract socket
  name/nonce, arm token) are computed at run time by the runner script, not in the profile.
- **Payload** — `app/src/main/jniLibs/arm64-v8a/libghostlock_s20.so`.
  This is the **g49 build** of the jojobear691 `SM-G781W-HYJ1-GhostLock-Temporary-Root`
  port: it is an `LD_PRELOAD` library driven by `IONSTACK_*` env vars (it reads
  `IONSTACK_KASLR_BASE`, `IONSTACK_STAGE=fops-page-hold`, `IONSTACK_RECLAIM_*`,
  `IONSTACK_FOPS_*`, …). It is **not** built by the app — it is a prebuilt `.so` with its
  sha256 pinned in `build.gradle.kts` (`verifyS20Payload`) and in the profile's
  `payload.sha256`; a different payload stops the build.
- The g49 chain also needs the four helpers beside it: `liba59_server.so`,
  `liba55_root_client.so`, `libperf_target.so`, `libhybrid_exp32.so` (external, git-ignored).
- Runner scripts: `app/src/main/assets/gl/` (`app_run_g49.sh`, `avc_client.sh`,
  `g49_wrapper.sh`).

So to make a PhantomSU build for another device (e.g. N986U1) you need:
1. a **profile** for your kernel release string with your offsets (the N986U1 offset table
   from the issue is the right input: `task_struct`/`cred`/symbol offsets + `target.h`
   values), and
2. a **payload** built with those same `target.h` offsets (or reuse the g49 payload if its
   hard-coded offsets match), with its sha256 put into the profile and the gradle check.

You do **not** use PhantomSU's "Load configuration" screen for this — the profile is an
asset inside the APK; the screen is for importing offsets files on-device.

## 5. Where everything is

```
README.md                                this map (Chinese version: README.md)
tmp/root/DO_NOT_REDERIVE.md              full evidence log A1–A844 (Chinese)
tmp/root/NEXT_SESSION.md                 current status + next experiments
tmp/root/target_c1q_419.h                N981U symbol/structure offsets
tmp/root/a59/                            a59 route scripts + a55_root_client + a59_server.so +
                                         ionstack_perf_target + smg781w_hybrid_exp32 (+ README)
tmp/root/artifacts/reboot_test.sh        reboot → oneclick_end → verify (multi-round)
tmp/root/artifacts/magisk_v31_nomemfd/   patched Magisk v31.1: patch, daemon.rs, module.rs, README
tmp/root/artifacts/magisk_v3_nomemfd     patched magisk binary (sha256 b7cff558…)
tmp/root/artifacts/n981u_lsposed/        13-step Zygisk+LSPosed flow (README, t9.sh, redo.sh,
                                         lspd_fixed3, regserial/, policy_live.sh)
tmp/root/artifacts/v32_redo.sh           redo.sh copy
```

Status (2027-01-03): **one-click flow works** — reboot → ~6.5–7 min → LSPosed activated
(adbkeep starts Shizuku → broadcast `N981U_ONECLICK` → Magisk app `N981uJobService` →
`N981uAuto.runAll`: Shizuku → in-app exploit (`N981uExploit`) → a55su → t9 → redo →
chcon → DEFEX symlink → policy → kill zygote64 → lspd → RegSerial → kill zygiskd64 →
fork → kill system_server). PhantomSU uninstalled. Reboot reliability test:
`tmp/root/artifacts/reboot_test.sh` (round 1: n=17, 406 s, lsposed×3 / libzygisk×3).
