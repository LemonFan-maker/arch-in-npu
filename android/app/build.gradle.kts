plugins {
    id("com.android.application")
    id("org.jetbrains.kotlin.plugin.compose")
}

val syncRuntimeAssets = tasks.register<Copy>("syncRuntimeAssets") {
    val rootRepo = rootProject.projectDir.parentFile
    val outDir = file("src/main/assets/runtime")
    into(outDir)
    val filesToCopy = listOf(
        File(rootRepo, "build/mvpu_arch"),
        File(rootRepo, "guest/Image-rv64"),
        File(rootRepo, "build/mvpu25_rv64.dtb"),
        File(rootRepo, "build/mvpu25_rv64_systemd.dtb")
    )
    filesToCopy.filter { it.exists() }.forEach { from(it) }
}

tasks.named("preBuild") {
    dependsOn(syncRuntimeAssets)
}

android {
    namespace = "com.archinnpu.manager"
    compileSdk {
        version = release(37) {
            minorApiLevel = 2
        }
    }

    defaultConfig {
        applicationId = "com.archinnpu.manager"
        minSdk = 33
        targetSdk = 35
        versionCode = 1
        versionName = "1.0.0"

        ndk {
            abiFilters += "arm64-v8a"
        }

        testInstrumentationRunner = "androidx.test.runner.AndroidJUnitRunner"
    }

    buildTypes {
        release {
            isMinifyEnabled = true
            isShrinkResources = true
            proguardFiles(
                getDefaultProguardFile("proguard-android-optimize.txt"),
                "proguard-rules.pro"
            )
        }
    }

    compileOptions {
        sourceCompatibility = JavaVersion.VERSION_17
        targetCompatibility = JavaVersion.VERSION_17
    }

    buildFeatures {
        compose = true
        buildConfig = true
    }

    packaging {
        resources {
            excludes += setOf(
                "/META-INF/{AL2.0,LGPL2.1}",
                "META-INF/DEPENDENCIES",
                "META-INF/LICENSE*",
                "META-INF/NOTICE*",
                "META-INF/versions/9/OSGI-INF/MANIFEST.MF",
                "META-INF/*.SF",
                "META-INF/*.DSA",
                "META-INF/*.RSA"
            )
        }
    }

    testOptions {
        unitTests.isReturnDefaultValues = true
    }
}

dependencies {
    val composeBom = platform("androidx.compose:compose-bom:2026.12.00")
    implementation(composeBom)

    implementation("androidx.core:core-ktx:1.15.0")
    implementation("androidx.lifecycle:lifecycle-runtime-ktx:2.9.0")
    implementation("androidx.lifecycle:lifecycle-runtime-compose:2.9.0")
    implementation("androidx.activity:activity-compose:1.13.0")

    implementation("androidx.compose.ui:ui")
    implementation("androidx.compose.ui:ui-graphics")
    implementation("androidx.compose.ui:ui-tooling-preview")
    implementation("androidx.compose.foundation:foundation")
    implementation("androidx.compose.animation:animation")
    implementation("androidx.compose.material3:material3")
    implementation("androidx.compose.material:material-icons-extended")

    implementation("io.github.kyant0:backdrop:2.0.2")
    implementation("com.materialkolor:material-kolor-material3:6.1.0")
    implementation("org.connectbot:termlib:0.5.2")
    implementation("com.hierynomus:sshj:0.50.0")
    implementation("net.i2p.crypto:eddsa:0.3.0")
    implementation("org.bouncycastle:bcprov-jdk18on:1.80")
    implementation("com.github.topjohnwu.libsu:core:6.0.0")
    implementation("androidx.datastore:datastore-preferences:1.1.4")
    implementation("com.google.zxing:core:3.5.3")
    implementation("org.jetbrains.kotlinx:kotlinx-coroutines-android:1.10.1")

    testImplementation("junit:junit:4.13.2")
    testImplementation("org.jetbrains.kotlinx:kotlinx-coroutines-test:1.10.1")
    testImplementation("org.json:json:20240303")
}
