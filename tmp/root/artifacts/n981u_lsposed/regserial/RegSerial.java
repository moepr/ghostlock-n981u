import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.util.Log;
import java.io.File;

public class RegSerial {
    static volatile IBinder daemonBinder;

    static String mode() {
        try {
            byte[] buf = new byte[16];
            java.io.FileInputStream in = new java.io.FileInputStream("/data/local/tmp/gl/regserial_mode");
            int n = in.read(buf);
            in.close();
            if (n > 0) return new String(buf, 0, n).trim();
        } catch (Throwable t) {}
        return "raw";
    }

    public static void main(String[] args) throws Exception {
        Binder stub = new Binder() {
            @Override
            protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) {
                int uid = Binder.getCallingUid();
                int pid = Binder.getCallingPid();
                try {
                    int ds = (data != null) ? data.dataSize() : -1;
                    Log.i("RegSerial", "onTransact code=" + code + " uid=" + uid + " pid=" + pid + " flags=" + flags + " dataSize=" + ds);
                    if (code == 2) {
                        IBinder b = (data != null) ? data.readStrongBinder() : null;
                        if (b != null) { daemonBinder = b; }
                        Log.i("RegSerial", "stored daemon binder: " + b + " total=" + daemonBinder);
                        return true;
                    }
                    if (code == 1) {
                        IBinder b = daemonBinder;
                        if (b == null) { Log.e("RegSerial", "code1 but daemonBinder null"); return false; }
                        if (reply != null) {
                            String m = mode();
                            if ("noexc".equals(m)) { reply.writeNoException(); }
                            reply.writeStrongBinder(b);
                            Log.i("RegSerial", "code1 replied binder mode=" + m);
                        } else {
                            Log.e("RegSerial", "code1 reply is null");
                        }
                        return true;
                    }
                } catch (Throwable t) {
                    Log.e("RegSerial", "onTransact err code=" + code, t);
                }
                return true;
            }
        };
        Class<?> sm = Class.forName("android.os.ServiceManager");
        java.lang.reflect.Method add = sm.getMethod("addService", String.class, IBinder.class);
        add.invoke(null, "serial", stub);
        Log.i("RegSerial", "serial registered (stub v2) mode=" + mode());
        java.lang.reflect.Method get = sm.getMethod("getService", String.class);
        Log.i("RegSerial", "getService(serial)=" + get.invoke(null, "serial"));
        new File("/data/local/tmp/gl/regserial_ready").createNewFile();
        Thread.sleep(3600L * 1000);
    }
}
