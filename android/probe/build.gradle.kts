// The device checks app (AL-01): a test tool, never part of a release. No library beyond Android's
// own, so nothing in it can hide what the device itself does.
plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "org.thimsy.launcher.probe"
    compileSdk = 35

    defaultConfig {
        applicationId = "org.thimsy.launcher.probe"
        minSdk = 30   // Android 11, the launcher's lowest version (D-10)
        targetSdk = 35
        versionCode = 1
        versionName = "0.1"
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    kotlinOptions {
        jvmTarget = "17"
    }
}

dependencies {
    testImplementation("junit:junit:4.13.2")
}
