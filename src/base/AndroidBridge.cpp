#include "AndroidBridge.h"

#if JUCE_ANDROID

namespace juce
{
    // juce_core's, which attaches the calling thread to Java if it has to.
    extern JNIEnv* getEnv() noexcept;
}

namespace carve::android
{

namespace
{
    jclass supportClass = nullptr;

    // Whether Java threw, which is then forgotten: the next call would not
    // be made with it pending.
    bool threw (JNIEnv* env)
    {
        if (! env->ExceptionCheck())
            return false;

        env->ExceptionDescribe();
        env->ExceptionClear();
        return true;
    }

    jmethodID find (JNIEnv* env, const char* method, const char* signature)
    {
        if (supportClass == nullptr)
            return nullptr;

        auto id = env->GetStaticMethodID (supportClass, method, signature);
        return threw (env) ? nullptr : id;
    }
}

void attach (JNIEnv* env, jclass support)
{
    supportClass = (jclass) env->NewGlobalRef (support);
}

juce::String callForText (const char* method, const void* bytes, size_t size)
{
    auto* env = juce::getEnv();
    auto id = find (env, method, "([B)[B");

    if (id == nullptr)
        return {};

    auto in = env->NewByteArray ((jsize) size);

    if (threw (env) || in == nullptr)
        return {};

    env->SetByteArrayRegion (in, 0, (jsize) size, static_cast<const jbyte*> (bytes));
    auto out = (jbyteArray) env->CallStaticObjectMethod (supportClass, id, in);
    juce::String result;

    if (! threw (env) && out != nullptr)
    {
        juce::HeapBlock<jbyte> text ((size_t) env->GetArrayLength (out) + 1, true);
        env->GetByteArrayRegion (out, 0, env->GetArrayLength (out), text);
        result = juce::String::fromUTF8 (reinterpret_cast<const char*> (text.get()), (int) env->GetArrayLength (out));
    }

    // Now rather than when the thread goes back to Java, which one of ours
    // never does.
    env->DeleteLocalRef (in);

    if (out != nullptr)
        env->DeleteLocalRef (out);

    return result;
}

bool callForBool (const char* method)
{
    auto* env = juce::getEnv();
    auto id = find (env, method, "()Z");

    if (id == nullptr)
        return false;

    const auto result = env->CallStaticBooleanMethod (supportClass, id);
    return ! threw (env) && result != JNI_FALSE;
}

void call (const char* method)
{
    auto* env = juce::getEnv();

    if (auto id = find (env, method, "()V"))
    {
        env->CallStaticVoidMethod (supportClass, id);
        threw (env);
    }
}

void callWithView (const char* method, void* view)
{
    auto* env = juce::getEnv();

    if (auto id = find (env, method, "(Landroid/view/View;)V"); id != nullptr && view != nullptr)
    {
        env->CallStaticVoidMethod (supportClass, id, (jobject) view);
        threw (env);
    }
}

} // namespace carve::android

#endif
