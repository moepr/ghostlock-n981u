# N981U a59 route — files

Exploit chain for SM-N981U (kernel 4.19.113-27095354), from uid 0 shell to the userspace
Magisk/Zygisk stack. All files here are what actually ran on the device
(`/data/local/tmp/gl/`); names match the device filenames.

| file | what it is | device name |
|---|---|---|
| `ionstack_perf_target` | perf-event KASLR leak (stage 1) | `ionstack_perf_target` |
| `smg781w_hybrid_exp32` | hybrid rb-tree write primitive (stage 2) | `smg781w_hybrid_exp32` |
| `a59_server.so` | uid-0 shell service (abstract socket `@smg986u1.g49`) | `a59_server.so` |
| `a55_root_client` | client for the a59 service (`a55su` wrapper uses it) | `a55_root_client` |
| `a59_loop.sh`, `do_a59.sh`, `launch_catcher8.sh`, `run_holder_n981u.sh` | runner scripts | same |

The page-holder payload (`libghostlock_s20.so` → device `ionstack_preload.g49.so`) is
not here — it is pinned in `moepr/PhantomSU` (`app/src/main/jniLibs/arm64-v8a/`,
sha256 `d3f2a38f5df561b8f3a2ea9e5591ffbecce49e667d5a7e2a8587423e422fe242`) and is also
embedded in the Magisk app build (`lib/arm64-v8a/libghostlock_s20.so`).

The two binaries in this folder (`ionstack_perf_target`, `smg781w_hybrid_exp32`) were
extracted from the `PhantomSU` release APK (`moepr/PhantomSU` v0.1-n981u,
`lib/arm64-v8a/libperf_target.so` and `libhybrid_exp32.so`) — the same stripped builds
that ran on the N981U. They are built from jojobear691's
SM-G781W-HYJ1-GhostLock-Temporary-Root port with N981U offsets.

sha256:
- `ionstack_perf_target` = `74820e1a77713d268185c405acde3c69dd9b891588ea403aa10e24a28b41923b`
- `smg781w_hybrid_exp32` = `0be24b81d99be78d33b078a222bfd9d674528497a56dd2d68120c8b4c2c7ab91`
