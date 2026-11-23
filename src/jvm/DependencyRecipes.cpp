#include "jvm/DependencyRecipes.h"

#include <QObject>
#include <QRegularExpression>

namespace DependencyRecipes {

namespace {

const QString kKsp = QStringLiteral("com.google.devtools.ksp");
const QString kSerialization = QStringLiteral("org.jetbrains.kotlin.plugin.serialization");
const QString kGoogleServices = QStringLiteral("com.google.gms.google-services");
const QString kHilt = QStringLiteral("com.google.dagger.hilt.android");

bool in(const QString &value, std::initializer_list<const char *> list)
{
    for (const char *s : list)
        if (value == QLatin1String(s))
            return true;
    return false;
}

} // namespace

QString repoName(Repo repo)
{
    switch (repo) {
    case Repo::MavenCentral: return QStringLiteral("Maven Central");
    case Repo::Google: return QStringLiteral("Google");
    case Repo::JitPack: return QStringLiteral("JitPack");
    case Repo::PluginPortal: return QStringLiteral("Gradle Plugin Portal");
    case Repo::Unknown: break;
    }
    return {};
}

const QList<Plugin> &knownPlugins()
{
    static const QList<Plugin> list = [] {
        QList<Plugin> l;
        auto add = [&l](const char *id, const char *alias, const char *from, Repo repo, const char *keywords, const char *description) {
            Plugin p;
            p.id = QLatin1String(id);
            p.alias = QLatin1String(alias);
            p.versionFrom = QLatin1String(from);
            p.repo = repo;
            p.keywords = QLatin1String(keywords);
            p.description = QLatin1String(description);
            l << p;
            return &l.last();
        };
        add("com.android.application", "android-application", "", Repo::Google, "android app agp", "Android app module (AGP)");
        add("com.android.library", "android-library", "", Repo::Google, "android library agp", "Android library module (AGP)");
        add("com.android.test", "android-test", "", Repo::Google, "android test agp", "Android test module (AGP)");
        add("org.jetbrains.kotlin.android", "kotlin-android", "kotlin", Repo::PluginPortal, "kotlin android",
            "Kotlin for Android (built into AGP 9 and newer)");
        add("org.jetbrains.kotlin.jvm", "kotlin-jvm", "kotlin", Repo::PluginPortal, "kotlin jvm", "Kotlin for the JVM");
        add("org.jetbrains.kotlin.multiplatform", "kotlin-multiplatform", "kotlin", Repo::PluginPortal, "kotlin kmp multiplatform",
            "Kotlin Multiplatform");
        add("org.jetbrains.kotlin.plugin.compose", "kotlin-compose", "kotlin", Repo::PluginPortal, "compose compiler kotlin",
            "Compose compiler (Kotlin 2)");
        add("org.jetbrains.kotlin.plugin.serialization", "kotlin-serialization", "kotlin", Repo::PluginPortal,
            "kotlinx serialization json kotlin", "Kotlin serialization compiler plugin (@Serializable)");
        add("org.jetbrains.kotlin.plugin.parcelize", "kotlin-parcelize", "kotlin", Repo::PluginPortal, "parcelize parcelable kotlin",
            "@Parcelize for Android Parcelable classes");
        add("org.jetbrains.kotlin.kapt", "kotlin-kapt", "kotlin", Repo::PluginPortal, "kapt annotation processing kotlin",
            "Java annotation processors from Kotlin (kapt)");
        add("org.jetbrains.kotlin.plugin.spring", "kotlin-spring", "kotlin", Repo::PluginPortal, "spring kotlin allopen", "Kotlin all-open for Spring");
        add("com.google.devtools.ksp", "ksp", "", Repo::PluginPortal, "ksp symbol processing annotation room hilt moshi",
            "Kotlin Symbol Processing: runs ksp(...) processors such as Room's and Hilt's");
        Plugin *hilt = add("com.google.dagger.hilt.android", "hilt-android", "library", Repo::PluginPortal, "hilt dagger dependency injection di",
                           "Hilt dependency injection");
        hilt->note = QObject::tr("Hilt also needs an Application class annotated with @HiltAndroidApp and named in the manifest.");
        Plugin *gms = add("com.google.gms.google-services", "google-services", "", Repo::Google, "google services firebase gms",
                          "Google services: reads google-services.json (Firebase)");
        gms->note = QObject::tr("The build fails until google-services.json from the Firebase console is in the app module's folder.");
        add("com.google.firebase.crashlytics", "firebase-crashlytics", "", Repo::Google, "firebase crashlytics crash", "Firebase Crashlytics");
        add("com.google.firebase.firebase-perf", "firebase-perf", "", Repo::Google, "firebase performance perf", "Firebase Performance Monitoring");
        add("com.google.firebase.appdistribution", "firebase-appdistribution", "", Repo::Google, "firebase app distribution",
            "Firebase App Distribution");
        Plugin *room = add("androidx.room", "room", "library", Repo::Google, "room database schema", "Room's schema export and test helpers");
        room->configBlock = QStringLiteral("room");
        room->configText = QStringLiteral("room {\n    schemaDirectory(\"$projectDir/schemas\")\n}");
        room->configGroovy = QStringLiteral("room {\n    schemaDirectory \"$projectDir/schemas\"\n}");
        add("androidx.navigation.safeargs.kotlin", "navigation-safeargs", "", Repo::Google, "navigation safe args safeargs",
            "Navigation Safe Args (Kotlin)");
        add("androidx.baselineprofile", "baselineprofile", "", Repo::Google, "baseline profile performance startup", "Baseline Profiles");
        add("com.google.android.libraries.mapsplatform.secrets-gradle-plugin", "secrets", "", Repo::Google, "secrets maps api key local properties",
            "Secrets: API keys from local.properties into BuildConfig / the manifest");
        add("com.google.protobuf", "protobuf", "", Repo::PluginPortal, "protobuf proto grpc", "Protocol Buffers code generation");
        add("app.cash.sqldelight", "sqldelight", "", Repo::PluginPortal, "sqldelight sql database", "SQLDelight");
        add("io.gitlab.arturbosch.detekt", "detekt", "", Repo::PluginPortal, "detekt lint static analysis", "detekt static analysis");
        add("org.jlleitschuh.gradle.ktlint", "ktlint", "", Repo::PluginPortal, "ktlint lint format style", "ktlint");
        add("com.diffplug.spotless", "spotless", "", Repo::PluginPortal, "spotless format", "Spotless formatting");
        add("org.jetbrains.kotlinx.kover", "kover", "", Repo::PluginPortal, "kover coverage", "Kover code coverage");
        add("org.jetbrains.dokka", "dokka", "", Repo::PluginPortal, "dokka documentation docs", "Dokka documentation");
        add("de.mannodermaus.android-junit5", "android-junit5", "", Repo::PluginPortal, "junit5 jupiter android test", "JUnit 5 for Android tests");
        add("com.github.ben-manes.versions", "versions", "", Repo::PluginPortal, "versions updates outdated", "Dependency update report");
        add("org.jetbrains.compose", "compose-multiplatform", "", Repo::PluginPortal, "compose multiplatform desktop", "Compose Multiplatform");
        add("io.ktor.plugin", "ktor", "", Repo::PluginPortal, "ktor server fat jar", "Ktor server packaging");
        add("org.springframework.boot", "spring-boot", "", Repo::PluginPortal, "spring boot", "Spring Boot");
        add("com.gradleup.shadow", "shadow", "", Repo::PluginPortal, "shadow fat jar uber", "Shadow (fat jars)");
        return l;
    }();
    return list;
}

const QList<Popular> &popularLibraries()
{
    static const QList<Popular> list = [] {
        static const char *const rows[][3] = {
            {"androidx.room:room-runtime", "room database sqlite orm", "Room: SQLite with compile-time checked queries"},
            {"com.google.dagger:hilt-android", "hilt dagger di dependency injection", "Hilt dependency injection"},
            {"androidx.hilt:hilt-navigation-compose", "hilt navigation compose viewmodel", "hiltViewModel() in Compose"},
            {"com.squareup.retrofit2:retrofit", "retrofit http rest api client network", "Retrofit: type-safe HTTP client"},
            {"com.squareup.retrofit2:converter-gson", "retrofit gson converter json", "Retrofit converter for Gson"},
            {"com.squareup.retrofit2:converter-kotlinx-serialization", "retrofit kotlinx serialization converter json",
             "Retrofit converter for kotlinx.serialization"},
            {"com.squareup.retrofit2:converter-moshi", "retrofit moshi converter json", "Retrofit converter for Moshi"},
            {"com.squareup.okhttp3:okhttp", "okhttp http client network", "OkHttp HTTP client"},
            {"com.squareup.okhttp3:logging-interceptor", "okhttp logging interceptor http network", "OkHttp request / response logging"},
            {"com.google.code.gson:gson", "gson json", "Gson JSON"},
            {"com.squareup.moshi:moshi-kotlin", "moshi json", "Moshi JSON with Kotlin support"},
            {"org.jetbrains.kotlinx:kotlinx-serialization-json", "kotlinx serialization json", "kotlinx.serialization JSON"},
            {"org.jetbrains.kotlinx:kotlinx-coroutines-android", "kotlinx coroutines android", "Coroutines on Android's main thread"},
            {"org.jetbrains.kotlinx:kotlinx-coroutines-core", "kotlinx coroutines flow", "Kotlin coroutines"},
            {"org.jetbrains.kotlinx:kotlinx-datetime", "kotlinx datetime date time", "kotlinx-datetime"},
            {"org.jetbrains.kotlinx:kotlinx-collections-immutable", "kotlinx immutable collections", "Immutable collections"},
            {"io.coil-kt.coil3:coil-compose", "coil image loading compose", "Coil image loading for Compose"},
            {"io.coil-kt.coil3:coil-network-okhttp", "coil image network okhttp", "Coil's network loading"},
            {"com.github.bumptech.glide:glide", "glide image loading", "Glide image loading"},
            {"io.insert-koin:koin-android", "koin di dependency injection android", "Koin dependency injection"},
            {"io.insert-koin:koin-androidx-compose", "koin compose di", "Koin for Compose"},
            {"androidx.navigation:navigation-compose", "navigation compose", "Navigation for Compose"},
            {"androidx.navigation:navigation-fragment-ktx", "navigation fragment", "Navigation for fragments"},
            {"androidx.datastore:datastore-preferences", "datastore preferences settings storage", "DataStore preferences"},
            {"androidx.work:work-runtime-ktx", "workmanager work background jobs", "WorkManager background work"},
            {"androidx.lifecycle:lifecycle-viewmodel-compose", "viewmodel lifecycle compose", "viewModel() in Compose"},
            {"androidx.lifecycle:lifecycle-runtime-compose", "lifecycle compose collectasstatewithlifecycle", "Lifecycle-aware Compose state"},
            {"androidx.compose.material:material-icons-extended", "icons material compose extended", "The full Material icon set"},
            {"androidx.compose.material3:material3", "material3 material design compose m3", "Material 3 for Compose"},
            {"androidx.paging:paging-compose", "paging compose pagination", "Paging for Compose"},
            {"androidx.camera:camera-camera2", "camerax camera", "CameraX"},
            {"androidx.camera:camera-view", "camerax camera preview", "CameraX PreviewView"},
            {"androidx.media3:media3-exoplayer", "exoplayer media3 video audio player", "ExoPlayer (Media3)"},
            {"androidx.biometric:biometric", "biometric fingerprint face", "Biometric prompt"},
            {"androidx.core:core-splashscreen", "splash screen splashscreen", "Splash screen"},
            {"androidx.appcompat:appcompat", "appcompat", "AppCompat"},
            {"com.google.android.material:material", "material components views", "Material Components for views"},
            {"androidx.constraintlayout:constraintlayout-compose", "constraintlayout compose", "ConstraintLayout for Compose"},
            {"androidx.browser:browser", "browser custom tabs", "Custom Tabs"},
            {"androidx.glance:glance-appwidget", "glance widget appwidget", "App widgets with Glance"},
            {"com.google.firebase:firebase-bom", "firebase bom", "Firebase BoM: versions of every Firebase library"},
            {"com.google.firebase:firebase-analytics", "firebase analytics", "Firebase Analytics"},
            {"com.google.firebase:firebase-auth", "firebase auth authentication login", "Firebase Authentication"},
            {"com.google.firebase:firebase-firestore", "firebase firestore database", "Cloud Firestore"},
            {"com.google.firebase:firebase-messaging", "firebase messaging push notifications fcm", "Firebase Cloud Messaging"},
            {"com.google.firebase:firebase-crashlytics", "firebase crashlytics crash reports", "Firebase Crashlytics"},
            {"com.google.android.gms:play-services-maps", "maps google play services", "Google Maps"},
            {"com.google.maps.android:maps-compose", "maps compose google", "Google Maps for Compose"},
            {"com.google.android.gms:play-services-location", "location gps fused play services", "Fused location"},
            {"com.google.mlkit:barcode-scanning", "barcode qr scanner scanning mlkit", "ML Kit barcode scanning"},
            {"com.google.android.play:review-ktx", "in-app review play rating", "In-app reviews"},
            {"com.google.android.play:app-update-ktx", "in-app update play", "In-app updates"},
            {"com.airbnb.android:lottie-compose", "lottie animation compose", "Lottie animations for Compose"},
            {"com.jakewharton.timber:timber", "timber logging log", "Timber logging"},
            {"com.squareup.leakcanary:leakcanary-android", "leakcanary leak memory", "LeakCanary memory leak detection"},
            {"io.ktor:ktor-client-okhttp", "ktor client http okhttp", "Ktor client (OkHttp engine)"},
            {"io.ktor:ktor-client-content-negotiation", "ktor client content negotiation json", "Ktor client content negotiation"},
            {"app.cash.sqldelight:android-driver", "sqldelight sql database", "SQLDelight Android driver"},
            {"io.mockk:mockk", "mockk mock test", "MockK mocking"},
            {"junit:junit", "junit test", "JUnit 4"},
            {"org.junit.jupiter:junit-jupiter", "junit5 jupiter test", "JUnit 5"},
            {"app.cash.turbine:turbine", "turbine flow test", "Turbine: testing Flows"},
            {"com.google.truth:truth", "truth assertions test", "Truth assertions"},
            {"org.robolectric:robolectric", "robolectric test", "Robolectric"},
            {"org.jetbrains.kotlinx:kotlinx-coroutines-test", "coroutines test kotlinx", "Coroutines test helpers"},
            {"androidx.test.espresso:espresso-core", "espresso ui test", "Espresso UI tests"},
            {"androidx.compose.ui:ui-test-junit4", "compose ui test junit4", "Compose UI tests"},
            {"com.android.tools:desugar_jdk_libs", "desugar desugaring java time", "Java 8+ APIs on old Android versions"},
            {"com.stripe:stripe-android", "stripe payments", "Stripe payments"},
            {"androidx.compose:compose-bom", "compose bom", "Compose BOM: versions of every Compose library"},
        };
        QList<Popular> l;
        for (const auto &r : rows) {
            const QString ga = QLatin1String(r[0]);
            l << Popular{ga.section(QLatin1Char(':'), 0, 0), ga.section(QLatin1Char(':'), 1), QLatin1String(r[1]), QLatin1String(r[2])};
        }
        return l;
    }();
    return list;
}

QString pluginAlias(const QString &id)
{
    for (const Plugin &p : knownPlugins())
        if (p.id == id)
            return p.alias;
    QString s = id;
    if (s.startsWith(QLatin1String("org.jetbrains.kotlin.plugin.")))
        s = QStringLiteral("kotlin-") + s.mid(28);
    else if (s.startsWith(QLatin1String("org.jetbrains.kotlin.")))
        s = QStringLiteral("kotlin-") + s.mid(21);
    else {
        const QStringList parts = s.split(QLatin1Char('.'), Qt::SkipEmptyParts);
        s = parts.size() >= 2 ? parts.at(parts.size() - 2) + QLatin1Char('-') + parts.last() : s;
    }
    s = s.toLower();
    s.replace(QLatin1Char('.'), QLatin1Char('-')).replace(QLatin1Char('_'), QLatin1Char('-'));
    return s;
}

Plugin plugin(const QString &id)
{
    for (const Plugin &p : knownPlugins())
        if (p.id == id)
            return p;
    Plugin p;
    p.id = id;
    p.alias = pluginAlias(id);
    if (id.startsWith(QLatin1String("org.jetbrains.kotlin.")))
        p.versionFrom = QStringLiteral("kotlin");
    if (id.startsWith(QLatin1String("com.android.")) || id.startsWith(QLatin1String("androidx.")) || id.startsWith(QLatin1String("com.google.firebase."))
        || id.startsWith(QLatin1String("com.google.gms.")))
        p.repo = Repo::Google;
    return p;
}

QString kotlinPluginId(const QString &shortName)
{
    if (shortName.startsWith(QLatin1String("plugin.")))
        return QStringLiteral("org.jetbrains.kotlin.") + shortName;
    if (in(shortName, {"android", "jvm", "multiplatform", "kapt", "js", "native.cocoapods"}))
        return QStringLiteral("org.jetbrains.kotlin.") + shortName;
    return QStringLiteral("org.jetbrains.kotlin.plugin.") + shortName;
}

bool isPlatformVariant(const QString &artifact)
{
    static const QRegularExpression re(QStringLiteral(
        R"(-(android|android-debug|androidnative(arm32|arm64|x64|x86)|desktop|jvm|jvmstubs|js|wasm-js|wasm-wasi|wasmjs|linuxx64|linuxarm64|)"
        R"(iosx64|iosarm64|iossimulatorarm64|macosx64|macosarm64|mingwx64|tvos(x64|arm64|simulatorarm64)|watchos(x64|arm32|arm64|simulatorarm64|devicearm64)|metadata|samples|lint)$)"));
    return re.match(artifact.toLower()).hasMatch();
}

Recipe recipeFor(const QString &group, const QString &artifact, bool hasKsp, bool hasKapt)
{
    Recipe r;
    const QString ga = group + QLatin1Char(':') + artifact;

    // Build-classpath artifacts (the old buildscript { dependencies { classpath(...) } } way): add the plugin instead.
    static const QList<QPair<QString, QString>> classpath{
        {QStringLiteral("com.android.tools.build:gradle"), QStringLiteral("com.android.application")},
        {QStringLiteral("org.jetbrains.kotlin:kotlin-gradle-plugin"), QStringLiteral("org.jetbrains.kotlin.android")},
        {QStringLiteral("org.jetbrains.kotlin:kotlin-serialization"), kSerialization},
        {QStringLiteral("org.jetbrains.kotlin:compose-compiler-gradle-plugin"), QStringLiteral("org.jetbrains.kotlin.plugin.compose")},
        {QStringLiteral("com.google.gms:google-services"), kGoogleServices},
        {QStringLiteral("com.google.firebase:firebase-crashlytics-gradle"), QStringLiteral("com.google.firebase.crashlytics")},
        {QStringLiteral("com.google.firebase:perf-plugin"), QStringLiteral("com.google.firebase.firebase-perf")},
        {QStringLiteral("com.google.dagger:hilt-android-gradle-plugin"), kHilt},
        {QStringLiteral("androidx.navigation:navigation-safe-args-gradle-plugin"), QStringLiteral("androidx.navigation.safeargs.kotlin")},
        {QStringLiteral("androidx.room:room-gradle-plugin"), QStringLiteral("androidx.room")},
        {QStringLiteral("com.google.devtools.ksp:symbol-processing-gradle-plugin"), kKsp},
        {QStringLiteral("com.google.android.libraries.mapsplatform.secrets-gradle-plugin:secrets-gradle-plugin"),
         QStringLiteral("com.google.android.libraries.mapsplatform.secrets-gradle-plugin")},
    };
    for (const auto &c : classpath)
        if (c.first == ga) {
            r.pluginInstead = c.second;
            return r;
        }
    if (artifact == group + QStringLiteral(".gradle.plugin")) { // a plugin marker
        r.pluginInstead = group;
        return r;
    }

    // Hilt
    if (ga == QLatin1String("com.google.dagger:hilt-android")) {
        r.plugins = {kKsp, kHilt};
        r.companions << Companion{group, QStringLiteral("hilt-compiler"), QStringLiteral("ksp"), true, QObject::tr("Hilt's code generator")};
        return r;
    }
    if (ga == QLatin1String("com.google.dagger:hilt-compiler") || ga == QLatin1String("com.google.dagger:hilt-android-compiler")
        || ga == QLatin1String("androidx.hilt:hilt-compiler") || ga == QLatin1String("com.google.dagger:dagger-compiler")) {
        r.configuration = QStringLiteral("ksp");
        r.plugins = {kKsp};
        return r;
    }
    if (ga == QLatin1String("com.google.dagger:hilt-android-testing")) {
        r.configuration = QStringLiteral("androidTestImplementation");
        r.companions << Companion{group, QStringLiteral("hilt-compiler"), QStringLiteral("kspAndroidTest"), true,
                                  QObject::tr("Hilt's code generator for instrumented tests")};
        return r;
    }
    // Room
    if (ga == QLatin1String("androidx.room:room-runtime")) {
        r.plugins = {kKsp};
        r.companions << Companion{group, QStringLiteral("room-compiler"), QStringLiteral("ksp"), true, QObject::tr("Room's code generator")};
        r.companions << Companion{group, QStringLiteral("room-ktx"), QStringLiteral("implementation"), false,
                                  QObject::tr("coroutine and Flow support (merged into room-runtime in Room 2.7)")};
        return r;
    }
    if (ga == QLatin1String("androidx.room:room-compiler")) {
        r.configuration = QStringLiteral("ksp");
        r.plugins = {kKsp};
        return r;
    }
    if (ga == QLatin1String("androidx.room:room-testing")) {
        r.configuration = QStringLiteral("androidTestImplementation");
        return r;
    }
    // Kotlin serialization
    if (group == QLatin1String("org.jetbrains.kotlinx") && artifact.startsWith(QLatin1String("kotlinx-serialization-"))) {
        r.plugins = {kSerialization};
        return r;
    }
    if (artifact.contains(QLatin1String("kotlinx-serialization")) || ga == QLatin1String("io.ktor:ktor-serialization-kotlinx-json")) {
        r.plugins = {kSerialization};
        return r;
    }
    // Firebase
    if (group == QLatin1String("com.google.firebase") && artifact != QLatin1String("firebase-bom")) {
        r.plugins = {kGoogleServices};
        if (artifact.startsWith(QLatin1String("firebase-crashlytics")))
            r.plugins << QStringLiteral("com.google.firebase.crashlytics");
        if (artifact.startsWith(QLatin1String("firebase-perf")))
            r.plugins << QStringLiteral("com.google.firebase.firebase-perf");
        return r;
    }
    // Desugaring
    if (ga == QLatin1String("com.android.tools:desugar_jdk_libs") || ga == QLatin1String("com.android.tools:desugar_jdk_libs_nio")) {
        r.configuration = QStringLiteral("coreLibraryDesugaring");
        r.desugaring = true;
        return r;
    }
    // Other code generators
    if (in(ga, {"com.squareup.moshi:moshi-kotlin-codegen", "com.github.bumptech.glide:ksp", "io.github.raamcosta.compose-destinations:ksp",
                "io.insert-koin:koin-ksp-compiler", "me.tatarka.inject:kotlin-inject-compiler-ksp", "com.google.dagger:dagger-android-processor"})) {
        r.configuration = QStringLiteral("ksp");
        r.plugins = {kKsp};
        return r;
    }
    if (ga == QLatin1String("com.github.bumptech.glide:compiler")) {
        r.configuration = hasKapt ? QStringLiteral("kapt") : QStringLiteral("annotationProcessor");
        return r;
    }
    // Debug-only tooling
    if (in(ga, {"androidx.compose.ui:ui-tooling", "androidx.compose.ui:ui-test-manifest", "com.squareup.leakcanary:leakcanary-android",
                "com.github.chuckerteam.chucker:library"})) {
        r.configuration = QStringLiteral("debugImplementation");
        if (ga == QLatin1String("com.github.chuckerteam.chucker:library"))
            r.companions << Companion{group, QStringLiteral("library-no-op"), QStringLiteral("releaseImplementation"), true,
                                      QObject::tr("the empty release build of Chucker")};
        return r;
    }
    // Instrumented (on-device) tests
    if (group.startsWith(QLatin1String("androidx.test")) || in(ga, {"androidx.compose.ui:ui-test-junit4", "io.mockk:mockk-android",
                                                                     "androidx.navigation:navigation-testing", "androidx.work:work-testing",
                                                                     "com.kaspersky.android-components:kaspresso"})) {
        r.configuration = QStringLiteral("androidTestImplementation");
        return r;
    }
    // Local unit tests
    if (in(ga, {"junit:junit", "io.mockk:mockk", "com.google.truth:truth", "app.cash.turbine:turbine", "org.jetbrains.kotlinx:kotlinx-coroutines-test",
                "androidx.arch.core:core-testing", "org.robolectric:robolectric", "io.kotest:kotest-runner-junit5", "org.assertj:assertj-core",
                "org.jetbrains.kotlin:kotlin-test", "org.jetbrains.kotlin:kotlin-test-junit", "org.jetbrains.kotlin:kotlin-test-junit5",
                "com.squareup.okhttp3:mockwebserver", "org.hamcrest:hamcrest"})
        || group == QLatin1String("org.junit.jupiter") || group.startsWith(QLatin1String("org.mockito")) || group == QLatin1String("io.kotest")) {
        r.configuration = artifact == QLatin1String("junit-jupiter-engine") || artifact == QLatin1String("junit-platform-launcher")
                              ? QStringLiteral("testRuntimeOnly")
                              : QStringLiteral("testImplementation");
        return r;
    }
    // An annotation processor nothing above knows: where the module runs processors.
    static const QRegularExpression processor(QStringLiteral(R"(-(compiler|processor|codegen|ksp)$)"));
    if (processor.match(artifact).hasMatch())
        r.configuration = hasKsp ? QStringLiteral("ksp") : hasKapt ? QStringLiteral("kapt") : QStringLiteral("annotationProcessor");
    return r;
}

} // namespace DependencyRecipes
