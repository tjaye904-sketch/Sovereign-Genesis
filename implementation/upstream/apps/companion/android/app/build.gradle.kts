plugins {
    id("com.android.application")
}

android {
    namespace = "org.sovereign.companion"
    compileSdk = 35

    defaultConfig {
        applicationId = "org.sovereign.companion"
        minSdk = 33
        targetSdk = 35
        versionCode = 1
        versionName = "0.1.0-l144"
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
        }
    }
}
