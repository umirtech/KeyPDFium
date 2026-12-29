import java.io.File

plugins {
    id("com.android.library") version "9.4.1"
    id("maven-publish")
}

group = "com.github.umirtech"
// Version tags use the form v1.0.0. JitPack sets VERSION to the tag and the
// Library Release workflow passes the tag through; strip the leading "v" so
// Maven/JitPack consumers and CI all use 1.0.0. Local builds can pass
// -Pversion=v1.0.0 or rely on the snapshot fallback.
val rawVersion = providers.gradleProperty("version")
    .orElse(providers.environmentVariable("VERSION"))
    .getOrElse("0.0.0-SNAPSHOT")
version = rawVersion.trim().removePrefix("v")

android {
    namespace = "com.umirtech.keypdfium"

    compileSdk {
        version = release(36)
    }

    defaultConfig {
        minSdk = 25
        consumerProguardFiles("consumer-rules.pro")
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_11
        targetCompatibility = JavaVersion.VERSION_11
    }

    buildTypes {
        release {
            isMinifyEnabled = false
        }
    }

    publishing {
        singleVariant("release") {
            withSourcesJar()
        }
    }
}

dependencies {
    implementation("org.bouncycastle:bcprov-jdk18on:1.87")
    implementation("org.bouncycastle:bcpkix-jdk18on:1.87")
    testImplementation("junit:junit:4.13.2")
}

// Never publish an AAR without the prebuilt native libraries. JitPack ignores
// a failing before_install in some build images, so fail the Gradle publish
// itself when any ABI is missing (fix: run native/fetch-native-libs.sh).
val verifyNativeLibs = tasks.register("verifyNativeLibs") {
    // Capture plain values (not the project/script object) so Gradle's
    // configuration cache can serialize this task reliably.
    val jniRoot = layout.projectDirectory.dir("src/main/jniLibs").asFile
    val abis = listOf("arm64-v8a", "armeabi-v7a", "x86", "x86_64")
    doLast {
        val missing = abis.filter { abi ->
            val file = File(jniRoot, "$abi/libkeypdfium.so")
            !file.isFile || file.length() == 0L
        }
        if (missing.isNotEmpty()) {
            throw GradleException(
                "Missing prebuilt native libraries for: ${missing.joinToString()}. " +
                    "Run native/fetch-native-libs.sh (or native/build-native.sh) first."
            )
        }
    }
}
tasks.configureEach {
    if (name == "preReleaseBuild") {
        dependsOn(verifyNativeLibs)
    }
}

afterEvaluate {
    publishing {
        publications {
            create<MavenPublication>("release") {
                artifactId = "KeyPDFium"
                from(components["release"])
                pom {
                    name.set("KeyPDFium")
                    description.set("Prebuilt Chromium PDFium native library and JNI bridge for Android.")
                    url.set("https://github.com/umirtech/KeyPDFium")
                    licenses {
                        license {
                            name.set("The Apache License, Version 2.0")
                            url.set("https://www.apache.org/licenses/LICENSE-2.0.txt")
                            distribution.set("repo")
                        }
                    }
                    scm {
                        url.set("https://github.com/umirtech/KeyPDFium")
                        connection.set("scm:git:https://github.com/umirtech/KeyPDFium.git")
                        developerConnection.set("scm:git:ssh://git@github.com/umirtech/KeyPDFium.git")
                    }
                }
            }
        }
    }
}
