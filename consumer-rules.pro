# Keep JNI holder/native method names intact for dynamic symbol lookup.
-keep class com.umirtech.keypdfium.NativePdfium { *; }
-keep class com.umirtech.keypdfium.NativePdfEditor { *; }
-keep class com.umirtech.keypdfium.NativePdfSignatures { *; }

# BouncyCastle registers provider algorithms reflectively.
-keep class org.bouncycastle.jcajce.provider.** { *; }
-keep class org.bouncycastle.jce.provider.** { *; }
-dontwarn org.bouncycastle.**
