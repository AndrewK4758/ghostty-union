import java.io.File
import java.util.Properties
import org.gradle.api.GradleException

plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.android")
    id("org.jetbrains.kotlin.plugin.compose")
}

val cmakeVersionRegex = Regex("""^project\(ghostty-union\s+VERSION\s+([0-9]+\.[0-9]+\.[0-9]+)\b""")
val defaultAppVersionName = rootProject.file("../../CMakeLists.txt")
    .takeIf { it.isFile }
    ?.useLines { lines ->
        lines.mapNotNull { cmakeVersionRegex.find(it.trim())?.groupValues?.get(1) }.firstOrNull()
    }
    ?: "1.8.0"

val gradleVersionCodeProp = providers.gradleProperty("versionCode").orNull
val rawVersionCode = gradleVersionCodeProp?.trim()
    ?: System.getenv("GHOSTTY_UNION_ANDROID_VERSION_CODE")?.trim()?.takeIf { it.isNotEmpty() }
    ?: "1"
val resolvedVersionCode = rawVersionCode.toIntOrNull()?.takeIf { it > 0 }
    ?: throw GradleException(
        "Invalid Android versionCode '$rawVersionCode': must be a positive integer " +
            "(pass -PversionCode=<int> or GHOSTTY_UNION_ANDROID_VERSION_CODE)."
    )

val gradleVersionNameProp = providers.gradleProperty("versionName").orNull
val rawVersionName = gradleVersionNameProp
    ?: System.getenv("GHOSTTY_UNION_ANDROID_VERSION_NAME")?.takeIf { it.isNotBlank() }
val resolvedVersionName = if (rawVersionName != null) {
    rawVersionName.trim().takeIf { it.isNotEmpty() }
        ?: throw GradleException(
            "Invalid Android versionName: must not be blank " +
                "(pass -PversionName=<version> or GHOSTTY_UNION_ANDROID_VERSION_NAME)."
        )
} else {
    defaultAppVersionName
}

val localProps = Properties().apply {
    val localPropsFile = rootProject.file("local.properties")
    if (localPropsFile.isFile) {
        localPropsFile.inputStream().use { load(it) }
    }
}

fun readSigningProp(key: String): String? =
    System.getenv(key)?.trim()?.takeIf { it.isNotEmpty() }
        ?: localProps.getProperty(key)?.trim()?.takeIf { it.isNotEmpty() }

val signingKeystorePath = readSigningProp("GHOSTTY_UNION_PLAY_KEYSTORE_FILE")
val signingKeystorePassword = readSigningProp("GHOSTTY_UNION_PLAY_KEYSTORE_PASSWORD")
val signingKeyAlias = readSigningProp("GHOSTTY_UNION_PLAY_KEY_ALIAS")
val signingKeyPassword = readSigningProp("GHOSTTY_UNION_PLAY_KEY_PASSWORD")

val signingProps = linkedMapOf(
    "GHOSTTY_UNION_PLAY_KEYSTORE_FILE" to signingKeystorePath,
    "GHOSTTY_UNION_PLAY_KEYSTORE_PASSWORD" to signingKeystorePassword,
    "GHOSTTY_UNION_PLAY_KEY_ALIAS" to signingKeyAlias,
    "GHOSTTY_UNION_PLAY_KEY_PASSWORD" to signingKeyPassword
)
val missingSigningKeys = signingProps.filterValues { it == null }.keys
val anySigningKeyPresent = signingProps.values.any { it != null }
val resolvedKeystoreFile = signingKeystorePath?.let { path ->
    File(path).let { candidate -> if (candidate.isAbsolute) candidate else rootProject.file(path) }
}
val hasValidReleaseSigning =
    missingSigningKeys.isEmpty() && resolvedKeystoreFile != null && resolvedKeystoreFile.isFile

val requireReleaseSigning =
    (providers.gradleProperty("requireReleaseSigning").orNull
        ?: System.getenv("GHOSTTY_UNION_REQUIRE_RELEASE_SIGNING"))
        ?.trim()
        ?.equals("true", ignoreCase = true) == true

if (requireReleaseSigning || anySigningKeyPresent) {
    if (missingSigningKeys.isNotEmpty()) {
        throw GradleException(
            "Android release signing configuration is incomplete. Missing: " +
                "${missingSigningKeys.joinToString(", ")}. Set all four values in " +
                "mobile/android/local.properties or environment variables."
        )
    }
    if (resolvedKeystoreFile == null || !resolvedKeystoreFile.isFile) {
        throw GradleException(
            "Android release signing keystore file does not exist: " +
                "${resolvedKeystoreFile?.path ?: signingKeystorePath}"
        )
    }
}

android {
    namespace = "com.ghosttyunion.android"
    compileSdk = 36
    ndkVersion = "27.2.12479018"

    defaultConfig {
        applicationId = "io.github.andrewk4758.ghosttyunion"
        minSdk = 26
        targetSdk = 36
        versionCode = resolvedVersionCode
        versionName = resolvedVersionName

        ndk {
            abiFilters += listOf("arm64-v8a", "x86_64")
        }

        externalNativeBuild {
            cmake {
                cppFlags += listOf("-std=c++20")
                arguments += listOf("-DANDROID_STL=c++_shared")
            }
        }
    }

    signingConfigs {
        create("release") {
            if (hasValidReleaseSigning) {
                storeFile = resolvedKeystoreFile
                storePassword = signingKeystorePassword
                keyAlias = signingKeyAlias
                keyPassword = signingKeyPassword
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
            ndk {
                debugSymbolLevel = "SYMBOL_TABLE"
            }
            if (hasValidReleaseSigning) {
                signingConfig = signingConfigs.getByName("release")
            }
        }
        debug {
            isDebuggable = true
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    kotlinOptions {
        jvmTarget = "17"
    }

    buildFeatures {
        compose = true
    }

    externalNativeBuild {
        cmake {
            path = file("src/main/cpp/CMakeLists.txt")
            version = "3.31.6"
        }
    }

    sourceSets {
        getByName("main") {
            jniLibs.srcDirs(file("../.prebuilt/jniLibs"))
        }
    }

    packaging {
        jniLibs {
            useLegacyPackaging = false
        }
    }

    testOptions {
        unitTests {
            isReturnDefaultValues = true
        }
    }
}

dependencies {
    val composeBom = platform("androidx.compose:compose-bom:2024.12.01")
    implementation(composeBom)

    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.activity:activity-compose:1.9.3")
    implementation("androidx.lifecycle:lifecycle-runtime-ktx:2.8.7")
    implementation("androidx.lifecycle:lifecycle-viewmodel-compose:2.8.7")
    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-graphics")
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-extended")

    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.9.0")
    implementation("com.squareup.okhttp3:okhttp:4.12.0")

    val cameraXVersion = "1.4.1"
    implementation("androidx.camera:camera-core:$cameraXVersion")
    implementation("androidx.camera:camera-camera2:$cameraXVersion")
    implementation("androidx.camera:camera-lifecycle:$cameraXVersion")
    implementation("androidx.camera:camera-view:$cameraXVersion")
    implementation("com.google.zxing:core:3.5.3")

    testImplementation("junit:junit:4.13.2")
    testImplementation("org.jetbrains.kotlinx:kotlinx-coroutines-test:1.9.0")
}
