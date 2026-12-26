package com.hashrock.carve;

import android.app.Activity;
import android.os.Bundle;

/** The one window. JUCE finds it by itself, and puts its views in it. (JUCE's
    own JuceActivity is for apps with push notifications, and calls native
    methods that are only there for those.) */
public class CarveActivity extends Activity
{
    @Override
    protected void onCreate (Bundle state)
    {
        super.onCreate (state);
        CarveSupport.activity = this;
    }

    @Override
    protected void onDestroy()
    {
        if (CarveSupport.activity == this)
            CarveSupport.activity = null;

        super.onDestroy();
    }
}
