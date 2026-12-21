plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
}

android {
    namespace = "com.thedarkness.recomp"
    compileSdk = 35
    ndkVersion = "27.1.12297006"

    defaultConfig {
        applicationId = "com.thedarkness.recomp"
        minSdk = 26          // Android 8.0+ (AAudio + Vulkan 1.1+ baseline for 64-bit phones)
        targetSdk = 35       // Android 15 ready (16 KB page-size support enabled in CMake)
        versionCode = 1
        versionName = "1.0.0-alpha"

        ndk {
            abiFilters += listOf("arm64-v8a")  // All 64-bit Android devices
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++20", "-fno-strict-aliasing")
                arguments += listOf(
                    "-DANDROID_STL=c++_shared",
                    "-DANDROID_PLATFORM=android-26"
                )
            }
        }
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
            signingConfig = signingConfigs.getByName("debug")
        }
        debug {
            isDebuggable = true
            isJniDebuggable = true
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.22.1"
        }
    }

    packaging {
        jniLibs {
            // Required by libadrenotools so hook libs (libmain_hook.so etc.) are extracted into nativeLibraryDir
            useLegacyPackaging = true
        }
    }
}

dependencies {
    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.appcompat:appcompat:1.7.0")
    implementation("com.google.android.material:material:1.12.0")
}
