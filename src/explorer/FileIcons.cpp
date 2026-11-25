#include "FileIcons.h"

#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"
#include "settings/ThemeManager.h"

#include <QFileInfo>
#include <QHash>
#include <QPainter>

namespace FileIcons {

namespace {

enum class Tint { Muted, Accent, Function, Type, Keyword, String, Number, Tag, Rename, Android };

struct Spec {
    const char *icon;
    Tint tint;
};

QColor colorFor(Tint t, const Theme &th)
{
    switch (t) {
    case Tint::Muted: return th.textMuted;
    case Tint::Accent: return th.accent;
    case Tint::Function: return th.function;
    case Tint::Type: return th.type;
    case Tint::Keyword: return th.keyword;
    case Tint::String: return th.string;
    case Tint::Number: return th.number;
    case Tint::Tag: return th.tag;
    case Tint::Rename: return th.gitRenamed;
    case Tint::Android: return th.brandAndroid;
    }
    return th.textMuted;
}

struct Tables {
    QHash<QString, Spec> byExtension;
    QHash<QString, Spec> byName; // exact lower-case file names
    Tables()
    {
        auto add = [this](const Spec &s, std::initializer_list<const char *> exts) {
            for (const char *e : exts)
                byExtension.insert(QString::fromLatin1(e), s);
        };
        const Spec code{"file-code", Tint::Function};
        add(code, {"c", "h", "cpp", "cc", "cxx", "c++", "hpp", "hh", "hxx", "h++", "ipp", "tpp", "inl", "ino", "ts", "tsx", "mts", "cts",
                   "qml", "cs", "dart"});
        add({"file-code", Tint::Type}, {"py", "pyw", "pyi", "js", "mjs", "cjs", "jsx", "lua", "pl"});
        add({"file-code", Tint::Keyword}, {"rs", "go", "java", "kt", "kts", "swift", "php", "rb", "scala", "zig", "hs", "ex", "exs"});
        add({"file-code", Tint::Tag}, {"html", "htm", "xhtml", "xml", "xsl", "xslt", "ui", "qrc", "plist", "rss", "atom", "xsd", "vue"});
        add({"file-code", Tint::Number}, {"css", "scss", "sass", "less"});
        add({"file-json", Tint::Type}, {"json", "jsonc", "webmanifest", "geojson"});
        add({"cog", Tint::Number}, {"yaml", "yml", "toml", "ini", "cfg", "conf", "config", "pro", "pri", "prf", "cmake", "mk", "gradle",
                                    "properties", "desktop", "env", "editorconfig"});
        add({"file-text", Tint::Accent}, {"md", "markdown", "mdown"});
        add({"arrow-left-right", Tint::Accent}, {"http", "rest"});
        add({"file-text", Tint::Muted}, {"txt", "log", "rst", "text", "csv", "tsv", "tex", "license", "pdf", "doc", "docx", "odt"});
        add({"file-terminal", Tint::String}, {"sh", "bash", "zsh", "ksh", "fish", "bat", "cmd", "ps1"});
        add({"image", Tint::Keyword}, {"png", "jpg", "jpeg", "gif", "webp", "bmp", "ico", "svg", "tif", "tiff", "avif", "icns"});

        byName.insert(QStringLiteral("cmakelists.txt"), {"cog", Tint::Number});
        byName.insert(QStringLiteral("makefile"), {"cog", Tint::Number});
        byName.insert(QStringLiteral("dockerfile"), {"cog", Tint::Number});
        byName.insert(QStringLiteral(".gitignore"), {"git-branch", Tint::Rename});
        byName.insert(QStringLiteral(".gitattributes"), {"git-branch", Tint::Rename});
        byName.insert(QStringLiteral(".gitmodules"), {"git-branch", Tint::Rename});
        byName.insert(QStringLiteral("license"), {"file-text", Tint::Muted});
        byName.insert(QStringLiteral("readme"), {"file-text", Tint::Accent});
        byName.insert(QStringLiteral(".bashrc"), {"file-terminal", Tint::String});
        byName.insert(QStringLiteral(".zshrc"), {"file-terminal", Tint::String});
        byName.insert(QStringLiteral(".profile"), {"file-terminal", Tint::String});
    }
};

// Icons are cached per theme: the cache empties itself when the theme changes.
struct Cache {
    QString theme;
    int revision = -1;
    Theme palette;
    QHash<QString, QIcon> icons;

    void sync()
    {
        const QString current = SettingsManager::instance().theme();
        if (current != theme || revision != ThemeManager::instance().revision()) {
            theme = current;
            revision = ThemeManager::instance().revision();
            palette = Theme::byName(current);
            icons.clear();
        }
    }
};

Cache &cache()
{
    static Cache c;
    c.sync();
    return c;
}

QIcon make(const char *icon, Tint tint, Cache &c)
{
    const QString key = QString::fromLatin1(icon) + QLatin1Char('|') + QString::number(int(tint));
    auto it = c.icons.constFind(key);
    if (it != c.icons.constEnd())
        return it.value();
    QColor col = colorFor(tint, c.palette);
    col.setAlphaF(0.92f);
    const QIcon ic = Icons::tinted(QStringLiteral(":/new-icons/") + QString::fromLatin1(icon) + QStringLiteral(".svg"), col);
    c.icons.insert(key, ic);
    return ic;
}

// The Kotlin logo (a filled shape, heavier than the line icons, so drawn a little smaller), with a terminal badge on
// scripts (*.kts that are not Gradle build scripts).
QIcon makeKotlin(bool script, Cache &c)
{
    const QString key = script ? QStringLiteral("kotlin|script") : QStringLiteral("kotlin");
    auto it = c.icons.constFind(key);
    if (it != c.icons.constEnd())
        return it.value();
    QColor col = colorFor(Tint::Keyword, c.palette);
    col.setAlphaF(0.92f);
    const QColor badge = colorFor(Tint::String, c.palette);
    QIcon icon;
    for (int size : {14, 16, 20, 24, 32}) {
        const qreal dpr = 2.0;
        QPixmap pm(QSize(size, size) * dpr);
        pm.setDevicePixelRatio(dpr);
        pm.fill(Qt::transparent);
        QPainter p(&pm);
        p.setRenderHint(QPainter::Antialiasing);
        p.setRenderHint(QPainter::SmoothPixmapTransform);
        const int logo = qRound(size * (script ? 0.70 : 0.78));
        const int at = script ? qRound(size * 0.04) : (size - logo) / 2;
        p.drawPixmap(QRect(at, at, logo, logo), Icons::pixmap(QStringLiteral(":/new-icons/kotlin.svg"), col, logo, dpr));
        if (script) {
            const int b = qRound(size * 0.58);
            const QRect br(size - b, size - b, b, b);
            p.setPen(Qt::NoPen);
            p.setBrush(c.palette.panel);
            p.drawEllipse(br);
            p.drawPixmap(br.adjusted(1, 1, -1, -1), Icons::pixmap(QStringLiteral(":/new-icons/terminal.svg"), badge, b - 2, dpr));
        }
        p.end();
        icon.addPixmap(pm);
    }
    c.icons.insert(key, icon);
    return icon;
}

ConfigBrand g_brand = ConfigBrand::Spring;
bool g_android = false;

} // namespace

bool setAndroid(bool on)
{
    if (g_android == on)
        return false;
    g_android = on;
    return true;
}

QIcon forFolder(const QString &path)
{
    // <module>/src/<set>/res
    if (g_android && path.endsWith(QLatin1String("/res")) && path.section(QLatin1Char('/'), -3, -3) == QLatin1String("src"))
        return make("android", Tint::Android, cache());
    return folder();
}

bool setConfigBrand(ConfigBrand brand)
{
    if (g_brand == brand)
        return false;
    g_brand = brand;
    return true;
}

QIcon forFile(const QString &fileName)
{
    static const Tables tables;
    Cache &c = cache();
    const QString lower = fileName.toLower();
    if (g_android && lower == QLatin1String("androidmanifest.xml"))
        return make("android", Tint::Android, c);
    auto n = tables.byName.constFind(lower);
    if (n != tables.byName.constEnd())
        return make(n->icon, n->tint, c);
    // "README.md" style: the stem decides when the extension is generic.
    const QString ext = QFileInfo(lower).suffix();
    // Ktor configuration: application.yaml / application.conf (HOCON) in a Ktor project.
    if (g_brand == ConfigBrand::Ktor && lower.startsWith(QLatin1String("application"))
        && (ext == QLatin1String("yml") || ext == QLatin1String("yaml") || ext == QLatin1String("conf")))
        return make("ktor", Tint::Accent, c);
    // Spring Boot configuration: application.properties / application-dev.yml / bootstrap.yaml ...
    if ((lower.startsWith(QLatin1String("application")) || lower.startsWith(QLatin1String("bootstrap")))
        && (ext == QLatin1String("properties") || ext == QLatin1String("yml") || ext == QLatin1String("yaml")))
        return make("spring", Tint::String, c);
    // Kotlin and Gradle: build scripts carry Gradle's logo, other scripts the Kotlin logo with a terminal badge.
    if (ext == QLatin1String("kts") || ext == QLatin1String("kt") || ext == QLatin1String("gradle")) {
        if (ext == QLatin1String("gradle") || lower.endsWith(QLatin1String(".gradle.kts")))
            return make("gradle", Tint::Number, c);
        return makeKotlin(ext == QLatin1String("kts"), c);
    }
    auto e = tables.byExtension.constFind(ext);
    if (e != tables.byExtension.constEnd())
        return make(e->icon, e->tint, c);
    return make("file", Tint::Muted, c);
}

QIcon module(bool app)
{
    return app ? make("smartphone", Tint::Android, cache()) : make("package", Tint::Accent, cache());
}

QIcon javaPackage()
{
    return make("folder", Tint::Type, cache());
}

QIcon folder()
{
    Cache &c = cache();
    return make("folder", Tint::Accent, c);
}

} // namespace FileIcons
