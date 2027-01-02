# N981U：Zygisk + LSPosed 2.2.3 激活流程（重启后恢复用）

从「刚开机（无 root）」到「LSPosed 管理器显示已激活」的完整 13 步。实测约 9 分钟。
前置：临时 root 链（Shizuku → PhantomSU → a55su）可用，见 `../../a59/` 与 `../../DO_NOT_REDERIVE.md` A766/A838。

设备端目录：`/data/local/tmp/gl/`（下面文件名均指这个目录）。

## 流程

1. **启动 Shizuku**（adb shell 或 Shizuku app 的无线调试启动）
   `adb shell sh /storage/emulated/0/Android/data/moe.shizuku.privileged.api/start.sh`
2. **PhantomSU 点「启动 root 会话」**（或跑 `n981u_chain.sh`：Shizuku → PhantomSU → 等 cleanup → `a55su id` = uid=0）
3. **加载 SELinux 策略**：`a55su sh /data/local/tmp/gl/t9.sh` → `load_rc=0`
4. **启动 magiskd**：`a55su sh /data/local/tmp/gl/v32/redo.sh` → magiskd 起来，`su` = `u:r:magisk:s0`、`magisk -v` = `0972f67d:MAGISK:R`
5. **chcon 两个 zygisk so**：
   `su -c 'chcon u:object_r:magisk_file:s0 /data/adb/modules/zygisk_lsposed/zygisk/arm64-v8a.so /data/adb/modules/zygisk_lsposed/zygisk/armeabi-v7a.so'`
   （每次重启后 restorecon 会还原成 adb_data_file，必须重做）
6. **DEFEX 软链**（zygisk companion 走白名单路径）：
   `su -c 'umount -l /debug_ramdisk/magisk; rm -f /debug_ramdisk/magisk; ln -s /system/bin/blkid /debug_ramdisk/magisk'`
   （/system/bin/blkid 已 bind 成改版 magisk 二进制，见 `../magisk_v31_nomemfd/`）
7. **live policy 5 条**：`su -c 'sh /data/local/tmp/gl/policy_live.sh'`（含 `allow zygote domain fd use`，解决 zygote 收模块 fd）
8. **kill zygote64**（framework 软重启，zygote 重新加载 libzygisk）：`su -c 'kill -9 $(pidof zygote64)'`
   等新 system_server 起来（adb 会短暂断，用 mDNS 重新找端口）
9. **启动 lspd**：`su -c 'umount -l /system/bin/vdc 2>/dev/null; mount --bind /data/local/tmp/gl/lspd_fixed3 /system/bin/vdc; setsid /system/bin/vdc >/dev/null 2>&1 &'`
   → `pidof lspd` 出现，`/data/adb/lspd/monitor` = `lspbridge-<uuid>`
10. **启动 RegSerial（serial 代理）**：`su -c 'setsid /system/bin/app_process -Djava.class.path=/data/local/tmp/gl/regserial.jar /system/bin RegSerial >/dev/null 2>&1 < /dev/null &'`
    → logcat `RegSerial: serial registered (stub v2)`
11. **kill zygiskd64**（重 spawn，读新 monitor）：`su -c 'kill -9 $(pidof zygiskd64)'` → 触发一次 app fork（如 `am force-stop/start com.android.settings`）→ `pidof zygiskd64` 出现
12. **kill system_server**：`su -c 'kill -9 $(pidof system_server)'` → 新 system_server 启动时 LSPosedFramework 来要 bridge：
    RegSerial 收到 `code=2`（lspd 的 daemon binder）→ `code=1`（system_server 来取）→ 回复 binder
    → lspd 日志 `system server context dispatched` / `binder received` / `sent service to bridge`
13. **验证**：启动 LSPosed 管理器（`org.lsposed.manager`）→ 显示「已激活 2.2.3 (7982) API 102」

## 关键点

- `LSPSystemServerService.d()` 需要 `ServiceManager.getService("serial")`，而 serial 要等 system_server fork 后 ~22s 才注册
  → 早期为 null → NPE。RegSerial 抢注 `serial` 的 stub：`code=2` 存 lspd 发来的 daemon binder，`code=1` 回给 system_server。
- `allow zygote domain fd use` 是 zygote 收模块 fd 的关键（4.19 无 memfd_file class，改版 magisk 走真 fd）。
- 整机重启后临时 root 链（magiskd/zygiskd64/lspd/RegSerial）全部丢失，需从第 1 步重来。
- 相关文档：`../../DO_NOT_REDERIVE.md` A766（a59）、A816（no-memfd 补丁）、A838（fd 授权/DEFEX/NBPROP）、A839（serial 竞态）、A840–A842（RegSerial/激活/重启恢复）。

## 文件清单

| 文件 | 说明 |
|---|---|
| `t9.sh` | 加载 policy_mod30.bin（`/data/local/tmp/gl/policy_mod30.bin`，1.5MB，设备上） |
| `redo.sh` | v32/redo.sh：tmpfs /debug_ramdisk + magisk 二进制 bind + magiskd 起 |
| `lspd_fixed3` | 启动 lspd（bind 到 /system/bin/vdc 跑 app_process） |
| `regserial/RegSerial.java` + `regserial.jar` | serial 代理 stub（code=2 存 binder / code=1 回 binder） |
| `policy_live.sh` | live policy 5 条 |
