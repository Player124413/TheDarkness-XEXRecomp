# Keep JNI callbacks invoked from native C++
-keep class com.thedarkness.recomp.NativeBridge {
    public static void onNativeRumble(int, int);
    native <methods>;
}
-keep class com.thedarkness.recomp.TouchLayout** { *; }
