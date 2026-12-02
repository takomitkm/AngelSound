package moe.aimo.saffault;

import android.app.Activity;
import android.os.Bundle;
import android.util.Log;

/* Tiny control activity: the test driver fires
 *   adb shell am start -a moe.aimo.saffault.SET -e fault write_throw
 * and this records the fault name for FaultProvider to read.  It shows no UI
 * and finishes immediately. */
public class ControlActivity extends Activity {
    static final String TAG = "SafFault";
    static final String PREFS = "saffault";
    static final String KEY_FAULT = "fault";

    @Override
    protected void onCreate(Bundle savedInstanceState) {
        super.onCreate(savedInstanceState);
        String fault = getIntent() != null ? getIntent().getStringExtra("fault") : null;
        if (fault == null) {
            fault = "none";
        }
        getSharedPreferences(PREFS, MODE_PRIVATE).edit().putString(KEY_FAULT, fault).apply();
        Log.w(TAG, "fault set to " + fault);
        finish();
    }
}
