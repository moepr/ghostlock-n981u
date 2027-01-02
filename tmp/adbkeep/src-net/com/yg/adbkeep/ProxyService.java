package com.yg.adbkeep;

import android.app.*;
import android.content.*;
import android.net.ConnectivityManager;
import android.net.ConnectivityManager.NetworkCallback;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkRequest;
import android.os.*;
import java.io.*;
import java.net.*;

/**
 * 固定端口 5555 → adbd 随机 TLS 端口 的本地转发。
 * 应用无权 setprop service.adb.tcp.port，只能自己提供固定入口。
 */
public class ProxyService extends Service {
    static final int NOTIF = 42;
    static final int[] PORTS = {5555, 5556, 5557};
    static final int LO = 30000, HI = 61000;
    volatile boolean running = true;
    volatile int boundPort = -1;
    volatile boolean wantRebind = false;
    volatile int upstream = -1;
    static String UP_HOST = "127.0.0.1";
    volatile boolean netDirty = false;
    volatile ServerSocket curSs = null;
    static volatile String bootReason = "";

    @Override public void onCreate() {
        super.onCreate();
        try {
            NotificationChannel ch = new NotificationChannel("adbkeep", "adbkeep", NotificationManager.IMPORTANCE_MIN);
            ((NotificationManager) getSystemService(NOTIFICATION_SERVICE)).createNotificationChannel(ch);
            Notification n = new Notification.Builder(this, "adbkeep")
                    .setContentTitle("adbkeep")
                    .setContentText("adb proxy")
                    .setSmallIcon(android.R.drawable.stat_sys_data_bluetooth)
                    .build();
            startForeground(NOTIF, n);
        } catch (Throwable t) { Keeper.log("startForeground fail: " + t); }
        registerNetCallback();
        startIpWatch();
        Thread th = new Thread(new Runnable() { public void run() { serve(); } }, "adbproxy");
        th.setDaemon(true);
        th.start();
    }


    /** 取本机 Wi-Fi IPv4（adbd 只绑在网卡上，不在 127.0.0.1） */
    static String localIp() {
        try {
            java.util.Enumeration<java.net.NetworkInterface> ifs = java.net.NetworkInterface.getNetworkInterfaces();
            while (ifs.hasMoreElements()) {
                java.net.NetworkInterface ni = ifs.nextElement();
                if (!ni.isUp() || ni.isLoopback()) continue;
                java.util.Enumeration<java.net.InetAddress> as = ni.getInetAddresses();
                while (as.hasMoreElements()) {
                    java.net.InetAddress a = as.nextElement();
                    if (a instanceof java.net.Inet4Address && !a.isLoopbackAddress())
                        return a.getHostAddress();
                }
            }
        } catch (Throwable ignored) {}
        return "127.0.0.1";
    }

    /** 探活一个端口：TCP connect 成功才算可用（nsd 可能给出过期端口） */
    boolean probePort(int p) {
        Socket so = new Socket();
        try { so.connect(new InetSocketAddress(UP_HOST, p), 800); return true; }
        catch (Throwable e) { return false; }
        finally { try { so.close(); } catch (Throwable ignored) {} }
    }

    /** 用 NsdManager 发现 adbd 广播的 _adb-tls-connect._tcp，拿真实 TLS 端口 */
    int findUpstream() {
        int p = nsdLookup();
        if (p > 0) {
            Keeper.log("nsd upstream :" + p);
            if (probePort(p)) return p;
            Keeper.log("nsd upstream " + p + " stale(connect fail), discard");
        }
        /* 无 TLS（adbd 处于 legacy TCP 模式）：直接用 5555 */
        Socket so = new Socket();
        try {
            so.connect(new InetSocketAddress(UP_HOST, 5555), 800);
            so.close();
            Keeper.log("nsd 失败，回退 legacy 5555");
            return 5555;
        } catch (Throwable ignored) { }
        finally { try { so.close(); } catch (Throwable ignored) {} }
        Keeper.log("nsd 失败，稍后重试（不扫端口，避免误认其它服务）");
        return -1;
    }

    int nsdLookup() {
        final java.util.concurrent.CountDownLatch latch = new java.util.concurrent.CountDownLatch(1);
        final java.util.concurrent.atomic.AtomicInteger port = new java.util.concurrent.atomic.AtomicInteger(-1);
        try {
            final android.net.nsd.NsdManager nsd =
                    (android.net.nsd.NsdManager) getSystemService(NSD_SERVICE);
            if (nsd == null) return -1;
            final java.util.List<android.net.nsd.NsdServiceInfo> pending =
                    java.util.Collections.synchronizedList(new java.util.ArrayList<android.net.nsd.NsdServiceInfo>());
            final boolean[] busy = {false};
            final Runnable[] pump = new Runnable[1];
            pump[0] = new Runnable() {
                public void run() {
                    if (busy[0]) return;
                    android.net.nsd.NsdServiceInfo info = null;
                    synchronized (pending) { if (!pending.isEmpty()) info = pending.remove(0); }
                    if (info == null) return;
                    busy[0] = true;
                    try {
                        nsd.resolveService(info, new android.net.nsd.NsdManager.ResolveListener() {
                            public void onResolveFailed(android.net.nsd.NsdServiceInfo i, int e) {
                                Keeper.log("nsd resolveFailed: " + i.getServiceName() + " err=" + e);
                                busy[0] = false;
                                pump[0].run();
                            }
                            public void onServiceResolved(android.net.nsd.NsdServiceInfo r) {
                                busy[0] = false;
                                int rp = r.getPort();
                                Keeper.log("nsd resolved :" + rp + " name=" + r.getServiceName());
                                if (probePort(rp)) { port.compareAndSet(-1, rp); latch.countDown(); }
                                else { Keeper.log("nsd resolved " + rp + " connect fail, skip"); pump[0].run(); }
                            }
                        });
                    } catch (Throwable t) { Keeper.log("nsd resolveService throw: " + t); busy[0] = false; }
                }
            };
            android.net.nsd.NsdManager.DiscoveryListener dl = new android.net.nsd.NsdManager.DiscoveryListener() {
                public void onStartDiscoveryFailed(String t, int e) { latch.countDown(); }
                public void onStopDiscoveryFailed(String t, int e) { }
                public void onDiscoveryStarted(String t) { }
                public void onDiscoveryStopped(String t) { }
                public void onServiceLost(android.net.nsd.NsdServiceInfo i) { }
                public void onServiceFound(android.net.nsd.NsdServiceInfo info) {
                    String ty = info.getServiceType();
                    Keeper.log("nsd found: " + info.getServiceName() + " type=" + ty);
                    if (ty != null && ty.contains("_adb-tls-connect")) { pending.add(info); pump[0].run(); }
                }
            };
            nsd.discoverServices("_adb-tls-connect._tcp", android.net.nsd.NsdManager.PROTOCOL_DNS_SD, dl);
            latch.await(12, java.util.concurrent.TimeUnit.SECONDS);
            try { nsd.stopServiceDiscovery(dl); } catch (Throwable ignored) { }
        } catch (Throwable t) { Keeper.log("nsd: " + t); }
        return port.get();
    }

    /** 兜底：并行扫本机网卡（可能命中错误端口，仅当 nsd 不可用时使用） */
    int scanUpstream() {
        final java.util.concurrent.atomic.AtomicInteger hit = new java.util.concurrent.atomic.AtomicInteger(-1);
        final int TH = 16;
        Thread[] ts = new Thread[TH];
        for (int t = 0; t < TH; t++) {
            final int tid = t;
            ts[t] = new Thread(new Runnable() {
                public void run() {
                    for (int p = LO + tid; p < HI; p += TH) {
                        if (!running || hit.get() > 0) return;
                        if (p >= 5555 && p <= 5557) continue;
                        Socket so = new Socket();
                        try { so.connect(new InetSocketAddress(UP_HOST, p), 30); hit.compareAndSet(-1, p); return; }
                        catch (Throwable ignored) { }
                        finally { try { so.close(); } catch (Throwable ignored) {} }
                    }
                }
            });
            ts[t].setDaemon(true); ts[t].start();
        }
        for (Thread t : ts) { try { t.join(90000); } catch (Throwable ignored) {} }
        return hit.get();
    }

    void registerNetCallback() {
        try {
            ConnectivityManager cm = (ConnectivityManager) getSystemService(CONNECTIVITY_SERVICE);
            if (cm == null) { Keeper.log("netcb: no cm"); return; }
            NetworkRequest req = new NetworkRequest.Builder()
                    .addCapability(NetworkCapabilities.NET_CAPABILITY_INTERNET).build();
            cm.registerNetworkCallback(req, new NetworkCallback() {
                @Override public void onAvailable(Network network) { onNetChange("onAvailable"); }
                @Override public void onLost(Network network) { onNetChange("onLost"); }
                @Override public void onCapabilitiesChanged(Network network, NetworkCapabilities caps) { onNetChange("onCapabilitiesChanged"); }
            });
            Keeper.log("netcb registered");
        } catch (Throwable t) { Keeper.log("netcb fail: " + t); }
    }

    void onNetChange(String why) {
        Keeper.log("net change: " + why);
        if ("onAvailable".equals(why)) {
            /* 网络回来时系统可能已把无线调试关掉（adb_wifi_enabled=0），立刻拉回 1 */
            try { Keeper.poke(this); } catch (Throwable ignored) { }
        }
        netDirty = true;
        try { ServerSocket s = curSs; if (s != null) s.close(); } catch (Throwable ignored) {}
    }

    void startIpWatch() {
        Thread t = new Thread(new Runnable() {
            public void run() {
                while (running) {
                    sleep(5000);
                    if (!running) return;
                    String ip = localIp();
                    if (ip != null && !"127.0.0.1".equals(ip) && !ip.equals(UP_HOST)) {
                        Keeper.log("ip changed: " + UP_HOST + " -> " + ip);
                        onNetChange("ip poll");
                    }
                }
            }
        });
        t.setDaemon(true); t.start();
    }

    void serve() {
        UP_HOST = localIp();
        Keeper.log("local ip = " + UP_HOST);
        while (running) {
            if (netDirty) {
                netDirty = false;
                String nip = localIp();
                Keeper.log("net change -> local ip: " + UP_HOST + " -> " + nip + ", reset upstream");
                UP_HOST = nip;
                upstream = -1;
            }
            ServerSocket ss = null;
            try {
                if (upstream <= 0) upstream = findUpstream();
                if (upstream <= 0) { sleep(5000); continue; }
                ss = null;
                int bound = -1;
                for (int p : PORTS) {
                    try {
                        ServerSocket t = new ServerSocket();
                        t.setReuseAddress(true);
                        t.bind(new InetSocketAddress(p));
                        ss = t; bound = p; break;
                    } catch (Throwable e) { Keeper.log("bind " + p + " fail: " + e); }
                }
                if (ss == null) { sleep(6000); continue; }
                curSs = ss;
                boundPort = bound;
                Keeper.log("listening :" + bound + " -> " + UP_HOST + ":" + upstream);
                if (bound != 5555) startUpgradeWatchdog();
                { final int bp = bound; Thread at = new Thread(new Runnable(){ public void run(){ sleep(3000); if (bp == boundPort) activateShizuku(); } }); at.setDaemon(true); at.start(); }
                while (running && !wantRebind && !netDirty) {
                    final Socket c = ss.accept();
                    final int up = upstream;
                    Thread t = new Thread(new Runnable() { public void run() { pipe(c, up); } });
                    t.setDaemon(true);
                    t.start();
                }
            } catch (Throwable t) {
                if (!netDirty) { Keeper.log("serve: " + t); sleep(4000); }
                upstream = -1;
            } finally { curSs = null; try { if (ss != null) ss.close(); } catch (Throwable ignored) {} }
            if (wantRebind) { wantRebind = false; boundPort = -1; Keeper.log("重绑端口..."); }
        }
    }

    /** 当前不是 5555 时，定期尝试抢回 5555（优先端口） */
    void startUpgradeWatchdog() {
        Thread t = new Thread(new Runnable() {
            public void run() {
                while (running && boundPort != 5555) {
                    sleep(60000);
                    if (!running || boundPort == 5555) return;
                    ServerSocket probe = null;
                    try {
                        probe = new ServerSocket();
                        probe.setReuseAddress(true);
                        probe.bind(new InetSocketAddress(5555));
                        probe.close();
                        Keeper.log("5555 空闲了，准备切换");
                        wantRebind = true;   /* 让 serve 循环重绑 */
                        return;
                    } catch (Throwable ignored) {
                        try { if (probe != null) probe.close(); } catch (Throwable ignored2) {}
                    }
                }
            }
        });
        t.setDaemon(true); t.start();
    }

    /** 用内置 adb + 已配对密钥，经本机代理拿 shell 并启动 Shizuku */
    void activateShizuku() {
        try {
            File dir = Installer.ensure(this);
            File bin = new File(dir, "adb");
            if (!bin.exists()) { Keeper.log("adb 不存在，跳过激活"); return; }
            String sh = "/storage/emulated/0/Android/data/moe.shizuku.privileged.api/start.sh";
            String c = run(dir, "connect", "127.0.0.1:" + boundPort);
            Keeper.log("adb connect -> " + c.trim());
            sleep(1200);
            String br = run(dir, "-s", "127.0.0.1:" + boundPort, "shell", "getprop ro.boot.bootreason").trim();
            bootReason = br;
            Keeper.log("bootreason = " + br);
            String raw = "";
            String out = "";
            for (int i = 0; i < 5; i++) {
                raw = run(dir, "-s", "127.0.0.1:" + boundPort, "shell",
                          "ps -A | grep -c shizuku_server");
                out = parseCount(raw);
                if (!out.isEmpty()) break;
                Keeper.log("shizuku raw(empty) = " + raw.trim());
                run(dir, "connect", "127.0.0.1:" + boundPort);
                sleep(1000);
            }
            Keeper.log("shizuku before = " + out);
            if (!out.isEmpty() && !"0".equals(out)) { Keeper.log("Shizuku 已在运行"); triggerOneClick(); return; }
            if (out.isEmpty()) { Keeper.log("adb shell 拿不到输出（adb 未连接/未授权），放弃启动 Shizuku"); triggerOneClick(); return; }
            String cmd = "P=$(pm path moe.shizuku.privileged.api 2>/dev/null | head -1); P=${P#package:}; "
                    + "D=${P%/*}/lib/arm64; "
                    + "if [ -x $D/libshizuku.so ]; then echo new_starter=$D/libshizuku.so; $D/libshizuku.so; "
                    + "else echo fallback_start_sh; sh " + sh + "; fi";
            String r = run(dir, "-s", "127.0.0.1:" + boundPort, "shell", cmd);
            Keeper.log("start -> " + r.trim());
            sleep(1500);
            String after = parseCount(run(dir, "-s", "127.0.0.1:" + boundPort, "shell",
                               "ps -A | grep -c shizuku_server"));
            Keeper.log("shizuku after = " + after);
            triggerOneClick();
        } catch (Throwable t) { Keeper.log("activate fail: " + t); }
    }

    /** 通知 Magisk 管理器执行一键 root（N981U_ONECLICK 导出广播接收器） */
    synchronized void triggerOneClick() {
        try {
            if (bootReason != null && bootReason.startsWith("kernel_panic")) {
                Keeper.log("kernel_panic boot (" + bootReason + "), skip auto oneclick");
                return;
            }
            long bootWall = System.currentTimeMillis() - android.os.SystemClock.elapsedRealtime();
            android.content.SharedPreferences sp = getSharedPreferences("n981u", MODE_PRIVATE);
            long last = sp.getLong("oneclick_boot_wall", 0L);
            if (last != 0L && Math.abs(bootWall - last) < 300000L) {
                Keeper.log("oneclick already sent this boot, skip bootWall=" + bootWall);
                return;
            }
            Intent i = new Intent("com.topjohnwu.magisk.action.N981U_ONECLICK");
            i.setPackage("com.topjohnwu.magisk");
            sendBroadcast(i);
            sp.edit().putLong("oneclick_boot_wall", bootWall).apply();
            Keeper.log("n981u oneclick broadcast sent bootWall=" + bootWall);
        } catch (Throwable t) { Keeper.log("n981u broadcast fail: " + t); }
    }

    /** 从 adb 输出里取出纯数字行（过滤 "* daemon not running..." 之类噪声） */
    static String parseCount(String out) {
        String best = "";
        for (String ln : out.split("\n")) {
            String t = ln.trim();
            if (t.matches("[0-9]+")) best = t;
        }
        return best;
    }

    String run(File dir, String... args) {
        StringBuilder sb = new StringBuilder();
        try {
            String[] cmd = new String[args.length + 1];
            cmd[0] = new File(dir, "adb").getAbsolutePath();
            System.arraycopy(args, 0, cmd, 1, args.length);
            ProcessBuilder pb = new ProcessBuilder(cmd);
            pb.environment().put("HOME", dir.getAbsolutePath() + "/home");
            pb.environment().put("LD_LIBRARY_PATH", dir.getAbsolutePath());
            pb.environment().put("ANDROID_ADB_SERVER_PORT", "5038");
            pb.redirectErrorStream(true);
            java.lang.Process pr = pb.start();
            BufferedReader br = new BufferedReader(new InputStreamReader(pr.getInputStream()));
            String line;
            while ((line = br.readLine()) != null) sb.append(line).append('\n');
            pr.waitFor();
        } catch (Throwable t) { Keeper.log("run " + java.util.Arrays.toString(args) + " -> " + t); }
        return sb.toString();
    }

    void pipe(Socket c, int up) {
        Socket u = null;
        try {
            u = new Socket();
            try { u.connect(new InetSocketAddress(UP_HOST, up), 1500); }
            catch (Throwable e) {
                /* 上游已失效：重扫一次再试 */
                Keeper.log("upstream " + up + " dead, rescan");
                upstream = -1;
                int np = findUpstream();
                if (np > 0) { upstream = np; up = np; u = new Socket(); u.connect(new InetSocketAddress(UP_HOST, up), 2000); }
                else throw e;
            }
            final Socket fc = c, fu = u;
            Thread t = new Thread(new Runnable() { public void run() { copy(fc, fu); } });
            t.setDaemon(true);
            t.start();
            copy(fu, fc);
            t.join(1500);
        } catch (Throwable t) {
            Keeper.log("pipe: " + t);
        } finally {
            try { c.close(); } catch (Throwable ignored) {}
            try { if (u != null) u.close(); } catch (Throwable ignored) {}
        }
    }

    static void copy(Socket a, Socket b) {
        byte[] buf = new byte[16384];
        try {
            InputStream in = a.getInputStream();
            OutputStream out = b.getOutputStream();
            int n;
            while ((n = in.read(buf)) > 0) { out.write(buf, 0, n); out.flush(); }
        } catch (Throwable ignored) {
        } finally { try { b.shutdownOutput(); } catch (Throwable ignored) {} }
    }

    static void sleep(long ms) { try { Thread.sleep(ms); } catch (Throwable ignored) {} }

    @Override public int onStartCommand(Intent i, int f, int s) { return START_STICKY; }
    @Override public IBinder onBind(Intent i) { return null; }
    @Override public void onDestroy() { running = false; super.onDestroy(); }
}
