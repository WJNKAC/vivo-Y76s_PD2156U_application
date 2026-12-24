package com.example.ashmemprobe;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.util.Log;

public class ProbeReceiver extends BroadcastReceiver {
    @Override
    public void onReceive(Context context, Intent intent) {
        Log.i("ASHMEMPROBE", "RECEIVER action=" + intent.getAction());
        Probe.runAll(context, intent.getStringExtra("uuid"));
    }
}
