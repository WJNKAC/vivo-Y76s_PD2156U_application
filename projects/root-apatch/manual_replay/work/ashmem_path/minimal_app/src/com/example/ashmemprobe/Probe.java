package com.example.ashmemprobe;

import android.content.Context;
import android.database.Cursor;
import android.database.CursorWindow;
import android.database.sqlite.SQLiteDatabase;
import android.os.Process;
import android.util.Log;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.InputStreamReader;

public class Probe {
    private static final String TAG = "ASHMEMPROBE";
    private static final long WINDOW = 2L * 1024 * 1024;

    static {
        System.loadLibrary("ashmemprobe");
    }

    private static native void nativeProbeNodes();
    private static native void nativeProbeLibcutils();
    private static native void nativeProbePath(String path);

    private static String readText(String path, int max) {
        StringBuilder sb = new StringBuilder();
        try {
            FileInputStream in = new FileInputStream(path);
            BufferedReader br = new BufferedReader(new InputStreamReader(in));
            String line;
            while ((line = br.readLine()) != null) {
                sb.append(line).append('\n');
                if (max > 0 && sb.length() >= max) {
                    sb.append("...<truncated>\n");
                    break;
                }
            }
            br.close();
        } catch (Throwable t) {
            sb.append("ERROR ").append(t).append('\n');
        }
        return sb.toString();
    }

    private static void logProc(String label) {
        Log.i(TAG, label + " PID=" + Process.myPid() + " TID=" + Process.myTid()
                + " UID=" + Process.myUid());
        Log.i(TAG, label + " ATTR=" + readText("/proc/self/attr/current", -1).trim());
        String maps = readText("/proc/self/maps", -1);
        for (String line : maps.split("\n")) {
            if (line.contains("ashmem") || line.contains("libcutils")
                    || line.contains("libandroid_runtime") || line.contains("libsqlite")
                    || line.contains("libc.so")) {
                Log.i(TAG, label + " MAP " + line);
            }
        }
        String fds = readText("/proc/self/fd", -1);
        for (String line : fds.split("\n")) {
            Log.i(TAG, label + " FD " + line);
        }
    }

    private static void testCursorWindow() {
        Log.i(TAG, "TEST_CURSORWINDOW begin size=" + WINDOW);
        try {
            CursorWindow w = new CursorWindow("ashmemprobe", WINDOW);
            Log.i(TAG, "TEST_CURSORWINDOW constructed");
            w.setNumColumns(1);
            boolean ok = w.allocRow();
            boolean put = w.putString("probe", 0, 0);
            String got = w.getString(0, 0);
            Log.i(TAG, "TEST_CURSORWINDOW ok=" + ok + " put=" + put + " got=" + got);
            w.close();
            Log.i(TAG, "TEST_CURSORWINDOW PASS");
        } catch (Throwable t) {
            Log.e(TAG, "TEST_CURSORWINDOW FAIL", t);
        }
    }

    private static void testSqlite(Context ctx) {
        Log.i(TAG, "TEST_SQLITE begin");
        SQLiteDatabase db = null;
        Cursor c = null;
        try {
            File f = new File(ctx.getFilesDir(), "probe.db");
            Log.i(TAG, "TEST_SQLITE path=" + f);
            db = SQLiteDatabase.openOrCreateDatabase(f, null);
            db.execSQL("CREATE TABLE IF NOT EXISTS t(id INTEGER PRIMARY KEY, v TEXT)");
            db.execSQL("DELETE FROM t");
            for (int i = 0; i < 1000; i++) {
                db.execSQL("INSERT INTO t(v) VALUES(?)", new Object[]{"row-" + i});
            }
            c = db.rawQuery("SELECT v FROM t ORDER BY id", null);
            int count = c.getCount();
            boolean moved = c.moveToFirst();
            String first = moved ? c.getString(0) : null;
            Log.i(TAG, "TEST_SQLITE count=" + count + " moved=" + moved + " first=" + first);
            c.close();
            c = null;
            db.close();
            db = null;
            Log.i(TAG, "TEST_SQLITE PASS");
        } catch (Throwable t) {
            Log.e(TAG, "TEST_SQLITE FAIL", t);
        } finally {
            if (c != null) try { c.close(); } catch (Throwable ignored) {}
            if (db != null) try { db.close(); } catch (Throwable ignored) {}
        }
    }

    private static void testDirectPaths(String uuidPath) {
        String bootId = readText("/proc/sys/kernel/random/boot_id", -1).trim();
        Log.i(TAG, "TEST_DIRECT boot_id=" + bootId);
        Log.i(TAG, "TEST_DIRECT legacy /dev/ashmem");
        nativeProbePath("/dev/ashmem");
        String uuid = uuidPath;
        if (uuid == null || uuid.length() == 0) {
            uuid = "/dev/ashmem" + bootId;
            Log.i(TAG, "TEST_DIRECT uuid from boot_id " + uuid);
        } else {
            Log.i(TAG, "TEST_DIRECT uuid from intent " + uuid);
        }
        if (uuid != null && uuid.length() > 0) {
            nativeProbePath(uuid);
        } else {
            Log.e(TAG, "TEST_DIRECT no uuid path");
        }
    }

    public static void runAll(Context ctx, String uuidPath) {
        Log.i(TAG, "RUN_BEGIN pid=" + Process.myPid() + " tid=" + Process.myTid()
                + " uid=" + Process.myUid());
        logProc("BEFORE");
        try {
            nativeProbeNodes();
        } catch (Throwable t) {
            Log.e(TAG, "NATIVE_NODES FAIL", t);
        }
        try {
            testDirectPaths(uuidPath);
        } catch (Throwable t) {
            Log.e(TAG, "TEST_DIRECT FAIL", t);
        }
        try {
            nativeProbeLibcutils();
        } catch (Throwable t) {
            Log.e(TAG, "NATIVE_LIBCUTILS FAIL", t);
        }
        testCursorWindow();
        testSqlite(ctx);
        logProc("AFTER");
        Log.i(TAG, "RUN_END");
    }
}
