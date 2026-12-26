package com.hashrock.carve;

import com.rmsl.juce.JuceApp;

public class CarveApp extends JuceApp
{
    static
    {
        System.loadLibrary ("juce_jni");
    }

    @Override
    public void onCreate()
    {
        // First: JUCE may start the app itself from the next line on.
        CarveSupport.start (this);
        super.onCreate();
    }
}
