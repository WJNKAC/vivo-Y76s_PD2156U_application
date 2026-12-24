package com.example.ashmemprobe;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;
import android.widget.TextView;

public class MainActivity extends Activity {
    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        TextView tv = new TextView(this);
        tv.setText("AshmemProbe ready; send broadcast com.example.ashmemprobe.RUN");
        setContentView(tv);
        Log.i("ASHMEMPROBE", "ACTIVITY_STARTED pid=" + android.os.Process.myPid());
    }
}
