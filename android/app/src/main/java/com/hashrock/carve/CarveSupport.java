package com.hashrock.carve;

import android.content.Context;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.provider.Settings;

import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.text.Normalizer;

/** What the app asks of Android that neither the NDK nor JUCE has. Called from
    C++ through src/base/AndroidBridge.h, on whichever thread it is on. Text
    goes over as UTF-8 bytes: JNI's own strings are not quite UTF-8. */
final class CarveSupport
{
    private static Context context;

    static void start (Context appContext)
    {
        context = appContext;
        attach();
    }

    private static native void attach();

    /** Microsoft's Shift_JIS (cp932), which the C library's iconv does not know. */
    static byte[] decodeShiftJis (byte[] bytes)
    {
        return new String (bytes, Charset.forName ("windows-31j")).getBytes (StandardCharsets.UTF_8);
    }

    static byte[] composed (byte[] utf8)
    {
        return Normalizer.normalize (new String (utf8, StandardCharsets.UTF_8), Normalizer.Form.NFC)
                         .getBytes (StandardCharsets.UTF_8);
    }

    static void hapticTap()
    {
        final Vibrator vibrator = context.getSystemService (Vibrator.class);

        if (vibrator != null && vibrator.hasVibrator())
            vibrator.vibrate (VibrationEffect.createPredefined (VibrationEffect.EFFECT_CLICK));
    }

    /** Settings > Accessibility > Remove animations sets this to nothing. */
    static boolean isMotionReduced()
    {
        return Settings.Global.getFloat (context.getContentResolver(), Settings.Global.ANIMATOR_DURATION_SCALE, 1.0f) == 0.0f;
    }
}
