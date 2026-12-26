package com.hashrock.carve;

import android.app.Activity;
import android.content.Context;
import android.net.Uri;
import android.os.VibrationEffect;
import android.os.Vibrator;
import android.provider.Settings;
import android.view.View;
import android.view.inputmethod.InputMethodManager;

import java.io.File;
import java.nio.charset.Charset;
import java.nio.charset.StandardCharsets;
import java.text.Normalizer;

/** What the app asks of Android that neither the NDK nor JUCE has. Called from
    C++ through src/base/AndroidBridge.h, on whichever thread it is on. Text
    goes over as UTF-8 bytes: JNI's own strings are not quite UTF-8. */
final class CarveSupport
{
    private static Context context;
    static Activity activity;   // while there is one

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

    /** The path of a file picked in the app's own folder (CarveDocuments), or
        nothing for one from anywhere else, which has none. */
    static byte[] ownFile (byte[] uri)
    {
        final File file = CarveDocuments.fileOf (context, Uri.parse (new String (uri, StandardCharsets.UTF_8)));
        return (file != null ? file.getPath() : "").getBytes (StandardCharsets.UTF_8);
    }

    /** Out of sight, still running: what the back button does at the end. */
    static void leave()
    {
        if (activity != null)
            activity.moveTaskToBack (true);
    }

    /** For a text field in `view`. Android ignores a window that asks before it
        has the focus, which one just opened gets some frames later: so this
        asks again for a second. */
    static void showKeyboard (View view)
    {
        showKeyboard (view, 20);
    }

    private static void showKeyboard (View view, int triesLeft)
    {
        final InputMethodManager keyboard = context.getSystemService (InputMethodManager.class);

        if (view.hasWindowFocus() && keyboard.isActive (view) && keyboard.showSoftInput (view, 0))
            return;

        if (triesLeft > 0)
            view.postDelayed (() -> showKeyboard (view, triesLeft - 1), 50);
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
