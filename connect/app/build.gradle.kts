import java.util.Properties

plugins {
    alias(libs.plugins.android.application)
    alias(libs.plugins.kotlin.compose)
}

// Подпись Ывак Inc.: ключ и пароли лежат вне репозитория, в ~/.android/yvak-release.properties
val yvakSigning = Properties().also { props ->
    val f = File(System.getProperty("user.home"), ".android/yvak-release.properties")
    if (f.isFile) f.inputStream().use { props.load(it) }
}

android {
    namespace = "inc.yvak.connect"
    compileSdk { version = release(36) }
    defaultConfig {
        applicationId = "inc.yvak.connect"
        minSdk = 29
        targetSdk = 36
        versionCode = 4
        versionName = "1.3"
    }
    signingConfigs {
        if (yvakSigning.getProperty("storeFile") != null) create("yvak") {
            storeFile = file(yvakSigning.getProperty("storeFile"))
            storePassword = yvakSigning.getProperty("storePassword")
            keyAlias = yvakSigning.getProperty("keyAlias")
            keyPassword = yvakSigning.getProperty("keyPassword")
        }
    }
    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            signingConfig = signingConfigs.findByName("yvak")
            proguardFiles(getDefaultProguardFile("proguard-android-optimize.txt"))
        }
    }
    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }
    buildFeatures { compose = true }
    packaging { resources { excludes += listOf("/META-INF/{AL2.0,LGPL2.1}", "kotlin/**", "DebugProbesKt.bin") } }
}

dependencies {
    implementation(libs.activity.compose)
    implementation(platform(libs.compose.bom))
    implementation(libs.compose.ui)
    implementation(libs.compose.material3)
    implementation(libs.compose.icons)
    implementation(libs.zxing)
    testImplementation(libs.junit)
}
