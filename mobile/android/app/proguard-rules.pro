# Keep NativeBridge class and all members intact for static JNI symbol resolution
# (Java_com_ghosttyunion_android_nativebridge_NativeBridge_* in JniEntry.cpp).
-keep class com.ghosttyunion.android.nativebridge.NativeBridge {
    *;
}
