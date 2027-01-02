# 改版 Magisk v31.1（N981U / 4.19 内核 no-memfd 补丁）

用于 SM-N981U（c1q，Linux 4.19.113）临时 root 链的 Magisk 主程序。基于 Magisk v31.1
（`git clone --depth 1 --branch v31.1 --recurse-submodules --shallow-submodules`），
打 3 处补丁后构建，产物 = `../magisk_v3_nomemfd`（2,713,192 B）。

## 补丁（`magisk_v31_nomemfd.patch`，共 39 行）

1. **`native/src/core/daemon.rs`** — `connect_daemon()`：去掉「/proc/self/exe 必须在 magisk tmpfs 下」
   的检查（只保留 read_link 失败判断）。本机 magiskd 从 `/system/bin/blkid` 白名单路径启动（DEFEX 绕过），
   原检查会 `Start daemon on magisk tmpfs` 失败。
2. **`native/src/core/module.rs`** — `collect_modules()`：`use_memfd = true` → `false`
   （4.19 内核没有 `memfd_file` 这个 SELinux class，不能走 memfd 传模块 so；改传真实 fd）。
3. **`native/src/core/module.rs`** — `MagiskD::...` 里禁用 magisk bin injection
   （本机 PATH 目录不在 DEFEX 白名单，注入 `/system/bin` 会被 DEFEX 杀）。

改后的完整文件：`daemon.rs`、`module.rs`（原路径 `native/src/core/`）。
patch sha256: `bbe9e67a02d62dad6182aeca1c0b3e5ec78efe9013227f0070ee9002345b0c6e`

## 构建（只在 186 构建机，212 不编译）

源码目录（原在 186 `/tmp/mk311/Magisk-31.1git`，已移到持久目录 `/root/mk311/Magisk-31.1git`）：

```bash
cd /root/mk311/Magisk-31.1git
git apply magisk_v31_nomemfd.patch   # 若从干净 v31.1 重新打
ANDROID_HOME=/opt/android-sdk python3 build.py -r native
# 产物：native/out/arm64-v8a/magisk（即 ../magisk_v3_nomemfd）
```

产物 sha256：`b7cff558af1c7e9473ee06eba3a3504b526e44a14bda4696605a2f09b0b7c23d`（2,713,192 B）
设备端位置：`/data/local/tmp/gl/v32/magisk`（并被 bind 到 `/system/bin/blkid`，见 A838/A842）

## 备注

- 该改版是「临时 root 链」的一环：`a55su` → `t9.sh` → `v32/redo.sh` 用它在 shell 上下文起 magiskd。
- 相关文档：`tmp/root/DO_NOT_REDERIVE.md` A816（no-memfd 补丁由来）、A838（fd 授权修复）、A842（重启恢复）。
