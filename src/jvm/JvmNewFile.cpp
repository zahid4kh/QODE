#include "jvm/JvmNewFile.h"

#include "jvm/JvmTools.h"
#include "platform/Platform.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>

namespace JvmNewFile {

namespace {

bool isJava(Kind k) { return k >= Kind::JavaClass; }

QString readHead(const QString &path)
{
    QFile f(path);
    if (!f.open(QIODevice::ReadOnly))
        return {};
    return QString::fromUtf8(f.read(16 * 1024));
}

const QStringList &keywords()
{
    static const QStringList k = {
        // Kotlin hard keywords
        QStringLiteral("as"), QStringLiteral("break"), QStringLiteral("class"), QStringLiteral("continue"), QStringLiteral("do"),
        QStringLiteral("else"), QStringLiteral("false"), QStringLiteral("for"), QStringLiteral("fun"), QStringLiteral("if"),
        QStringLiteral("in"), QStringLiteral("interface"), QStringLiteral("is"), QStringLiteral("null"), QStringLiteral("object"),
        QStringLiteral("package"), QStringLiteral("return"), QStringLiteral("super"), QStringLiteral("this"), QStringLiteral("throw"),
        QStringLiteral("true"), QStringLiteral("try"), QStringLiteral("typealias"), QStringLiteral("typeof"), QStringLiteral("val"),
        QStringLiteral("var"), QStringLiteral("when"), QStringLiteral("while"),
        // Java
        QStringLiteral("abstract"), QStringLiteral("boolean"), QStringLiteral("byte"), QStringLiteral("case"), QStringLiteral("catch"),
        QStringLiteral("char"), QStringLiteral("default"), QStringLiteral("double"), QStringLiteral("enum"), QStringLiteral("extends"),
        QStringLiteral("final"), QStringLiteral("float"), QStringLiteral("goto"), QStringLiteral("implements"), QStringLiteral("import"),
        QStringLiteral("instanceof"), QStringLiteral("int"), QStringLiteral("long"), QStringLiteral("native"), QStringLiteral("new"),
        QStringLiteral("private"), QStringLiteral("protected"), QStringLiteral("public"), QStringLiteral("short"), QStringLiteral("static"),
        QStringLiteral("switch"), QStringLiteral("synchronized"), QStringLiteral("throws"), QStringLiteral("transient"),
        QStringLiteral("void"), QStringLiteral("volatile"), QStringLiteral("const")};
    return k;
}

// What a Compose file needs to know about its module.
struct ComposeContext {
    QString theme, themePackage; // the module's `@Composable fun <X>Theme(`
    bool material3 = true;
    bool viewModelCompose = false; // lifecycle-viewmodel-compose (viewModel()) is declared
};

ComposeContext composeContext(const QString &dir)
{
    ComposeContext c;
    QString root;
    JvmTools::folderPackage(dir + QStringLiteral("/X.kt"), &root);
    if (root.isEmpty())
        return c;
    const QString module = QDir::cleanPath(root + QStringLiteral("/../../..")); // <module>/src/<set>/kotlin
    QString build;
    for (const char *f : {"build.gradle.kts", "build.gradle"})
        if (build.isEmpty())
            build = readHead(module + QLatin1Char('/') + QLatin1String(f));
    // Material 3 unless the build has Material (2) only (androidx.compose.material:material / libs.androidx.material).
    c.material3 = build.contains(QLatin1String("material3")) || !build.contains(QLatin1String("material"));
    c.viewModelCompose = build.contains(QLatin1String("viewmodel-compose")) || build.contains(QLatin1String("viewmodel.compose"));
    static const QRegularExpression themeRe(QStringLiteral(R"(@Composable\s+fun\s+(\w+Theme)\s*\()"));
    int seen = 0;
    for (const char *set : {"main/kotlin", "main/java"}) {
        QDirIterator it(module + QStringLiteral("/src/") + QLatin1String(set), {QStringLiteral("*.kt")}, QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext() && seen < 400 && c.theme.isEmpty()) {
            const QString f = it.next();
            ++seen;
            if (!QFileInfo(f).fileName().contains(QLatin1String("Theme")))
                continue;
            const QString text = readHead(f);
            if (const QRegularExpressionMatch m = themeRe.match(text); m.hasMatch()) {
                c.theme = m.captured(1);
                c.themePackage = JvmTools::declaredPackage(text);
            }
        }
    }
    return c;
}

// The imports block: sorted, without duplicates and without the file's own package.
QString importsOf(QStringList names, const QString &pkg)
{
    names.removeDuplicates();
    names.sort();
    QString out;
    for (const QString &n : std::as_const(names))
        if (n.section(QLatin1Char('.'), 0, -2) != pkg)
            out += QStringLiteral("import ") + n + QLatin1Char('\n');
    return out.isEmpty() ? out : out + QLatin1Char('\n');
}

// "Theme {\n    body\n}" with the module's theme, or the body alone when there is none.
QString themed(const ComposeContext &c, const QString &body, const QString &indent)
{
    if (c.theme.isEmpty())
        return indent + body;
    QString inner = body;
    inner.replace(QLatin1Char('\n'), QLatin1Char('\n') + indent + QStringLiteral("    "));
    return indent + c.theme + QStringLiteral(" {\n") + indent + QStringLiteral("    ") + inner + QLatin1Char('\n') + indent + QLatin1Char('}');
}

} // namespace

QList<KindInfo> kinds(bool kotlin, bool compose)
{
    if (kotlin && compose)
        return kinds(true) + QList<KindInfo>{
            {Kind::Composable, QStringLiteral("Composable function"), QChar(0x0192), 4},
            {Kind::ComposeScreen, QStringLiteral("Composable screen + ViewModel"), QLatin1Char('M'), 1},
            {Kind::ComposeActivity, QStringLiteral("Activity"), QLatin1Char('A'), 0},
        };
    if (kotlin)
        return {
            {Kind::Class, QStringLiteral("Class"), QLatin1Char('C'), 0},
            {Kind::File, QStringLiteral("File"), QLatin1Char('K'), 4},
            {Kind::Interface, QStringLiteral("Interface"), QLatin1Char('I'), 1},
            {Kind::DataClass, QStringLiteral("Data class"), QLatin1Char('D'), 0},
            {Kind::ValueClass, QStringLiteral("Value class"), QLatin1Char('V'), 0},
            {Kind::SealedClass, QStringLiteral("Sealed class"), QLatin1Char('S'), 0},
            {Kind::SealedInterface, QStringLiteral("Sealed interface"), QLatin1Char('S'), 1},
            {Kind::EnumClass, QStringLiteral("Enum class"), QLatin1Char('E'), 2},
            {Kind::Object, QStringLiteral("Object"), QLatin1Char('O'), 2},
            {Kind::Annotation, QStringLiteral("Annotation"), QLatin1Char('@'), 3},
        };
    return {
        {Kind::JavaClass, QStringLiteral("Class"), QLatin1Char('C'), 0},
        {Kind::JavaInterface, QStringLiteral("Interface"), QLatin1Char('I'), 1},
        {Kind::JavaRecord, QStringLiteral("Record"), QLatin1Char('R'), 4},
        {Kind::JavaEnum, QStringLiteral("Enum"), QLatin1Char('E'), 2},
        {Kind::JavaAnnotation, QStringLiteral("Annotation"), QLatin1Char('@'), 3},
        {Kind::JavaAbstractClass, QStringLiteral("Abstract class"), QLatin1Char('A'), 0},
        {Kind::JavaException, QStringLiteral("Exception"), QLatin1Char('X'), 0},
    };
}

QString packageFor(const QString &dir, bool *known)
{
    if (known)
        *known = true;
    const QDir d(dir);
    // A file already in the folder says what the package is (Kotlin folders need not spell out the root package).
    for (const QString &name : d.entryList({QStringLiteral("*.kt"), QStringLiteral("*.java")}, QDir::Files, QDir::Name)) {
        int line = -1;
        const QString pkg = JvmTools::declaredPackage(readHead(d.filePath(name)), &line);
        if (line >= 0)
            return pkg;
    }
    const QString folder = JvmTools::folderPackage(dir + QStringLiteral("/X.kt"));
    if (!folder.isNull())
        return folder;
    if (known)
        *known = false;
    return QString();
}

bool isSourceFolder(const QString &dir)
{
    if (!JvmTools::folderPackage(dir + QStringLiteral("/X.kt")).isNull())
        return true;
    return !QDir(dir).entryList({QStringLiteral("*.kt"), QStringLiteral("*.java")}, QDir::Files).isEmpty();
}

bool kotlinFits(const QString &dir)
{
    QString root;
    JvmTools::folderPackage(dir + QStringLiteral("/X.kt"), &root);
    if (root.endsWith(QLatin1String("/kotlin")) || !QDir(dir).entryList({QStringLiteral("*.kt")}, QDir::Files).isEmpty())
        return true;
    if (root.isEmpty())
        return false;
    // src/<set>/java in a module whose build applies Kotlin.
    const QString module = root + QStringLiteral("/../../.."); // <module>/src/<set>/java
    for (const char *f : {"build.gradle.kts", "build.gradle", "pom.xml"}) {
        const QString text = readHead(QDir::cleanPath(module + QLatin1Char('/') + QLatin1String(f)));
        if (text.contains(QLatin1String("kotlin")))
            return true;
    }
    return false;
}

bool javaFits(const QString &dir)
{
    QString root;
    JvmTools::folderPackage(dir + QStringLiteral("/X.java"), &root);
    return root.endsWith(QLatin1String("/java")) || !QDir(dir).entryList({QStringLiteral("*.java")}, QDir::Files).isEmpty();
}

Result generate(Kind kind, const QString &dir, const QString &input)
{
    Result r;
    const bool java = isJava(kind);
    QString text = input.trimmed();
    for (const char *ext : {".kt", ".java", ".kts"})
        if (text.endsWith(QLatin1String(ext)))
            text.chop(int(qstrlen(ext)));
    if (text.isEmpty()) {
        r.error = QStringLiteral("Enter a name.");
        return r;
    }
    const QStringList parts = text.split(QLatin1Char('.'));
    static const QRegularExpression ident(QStringLiteral(R"(^[A-Za-z_$][\w$]*$)"));
    for (const QString &p : parts) {
        if (!ident.match(p).hasMatch()) {
            r.error = p.isEmpty() ? QStringLiteral("A name part is empty.") : QStringLiteral("\"%1\" is not a valid name.").arg(p);
            return r;
        }
        if (keywords().contains(p)) {
            r.error = QStringLiteral("\"%1\" is a keyword.").arg(p);
            return r;
        }
        if (const QString bad = Platform::invalidFileName(p); !bad.isEmpty()) { // Windows: a class or package "Con"
            r.error = bad;
            return r;
        }
    }
    const QString name = parts.last();
    const QStringList subPackages = parts.mid(0, parts.size() - 1);
    QString pkg = packageFor(dir);
    for (const QString &s : subPackages)
        pkg = pkg.isEmpty() ? s : pkg + QLatin1Char('.') + s;
    QString folder = dir;
    for (const QString &s : subPackages)
        folder += QLatin1Char('/') + s;
    // Compose kinds name their files after what they hold: ProfileScreen + ProfileViewModel, SettingsActivity.
    const bool compose = kind == Kind::Composable || kind == Kind::ComposeScreen || kind == Kind::ComposeActivity;
    QString fileName = name;
    QString base = name;
    if (kind == Kind::ComposeScreen) {
        if (base.endsWith(QLatin1String("Screen")) && base.size() > 6)
            base.chop(6);
        fileName = base + QStringLiteral("Screen");
    } else if (kind == Kind::ComposeActivity) {
        if (base.endsWith(QLatin1String("Activity")) && base.size() > 8)
            base.chop(8);
        fileName = base + QStringLiteral("Activity");
    }
    r.path = QDir::cleanPath(folder + QLatin1Char('/') + fileName + (java ? QStringLiteral(".java") : QStringLiteral(".kt")));
    if (QFileInfo::exists(r.path)) {
        r.error = QStringLiteral("%1 already exists.").arg(QFileInfo(r.path).fileName());
        return r;
    }
    const QString viewModelPath = QDir::cleanPath(folder + QLatin1Char('/') + base + QStringLiteral("ViewModel.kt"));
    if (kind == Kind::ComposeScreen && QFileInfo::exists(viewModelPath)) {
        r.error = QStringLiteral("%1 already exists.").arg(QFileInfo(viewModelPath).fileName());
        return r;
    }
    QString composeText;
    if (compose) {
        const ComposeContext c = composeContext(dir);
        const QString m = c.material3 ? QStringLiteral("androidx.compose.material3.") : QStringLiteral("androidx.compose.material.");
        QStringList imports{QStringLiteral("androidx.compose.ui.Modifier"), m + QStringLiteral("Text")};
        if (!c.theme.isEmpty())
            imports << (c.themePackage.isEmpty() ? c.theme : c.themePackage + QLatin1Char('.') + c.theme);
        QString code;
        switch (kind) {
        case Kind::Composable:
            imports << QStringLiteral("androidx.compose.runtime.Composable") << QStringLiteral("androidx.compose.ui.tooling.preview.Preview");
            code = QStringLiteral("@Composable\nfun %1(modifier: Modifier = Modifier) {\n    \x01Text(text = \"%1\", modifier = modifier)\n}\n\n"
                                  "@Preview(showBackground = true)\n@Composable\nprivate fun %1Preview() {\n%2\n}\n")
                       .arg(name, themed(c, name + QStringLiteral("()"), QStringLiteral("    ")));
            break;
        case Kind::ComposeScreen: {
            imports << QStringLiteral("androidx.compose.runtime.Composable") << QStringLiteral("androidx.compose.ui.tooling.preview.Preview")
                    << QStringLiteral("androidx.compose.runtime.collectAsState") << QStringLiteral("androidx.compose.runtime.getValue");
            QString params;
            if (c.viewModelCompose) {
                imports << QStringLiteral("androidx.lifecycle.viewmodel.compose.viewModel");
                params = QStringLiteral("    modifier: Modifier = Modifier,\n    viewModel: %1ViewModel = viewModel(),\n").arg(base);
            } else {
                params = QStringLiteral("    viewModel: %1ViewModel,\n    modifier: Modifier = Modifier,\n").arg(base);
            }
            code = QStringLiteral("@Composable\nfun %1Screen(\n%2) {\n    val state by viewModel.uiState.collectAsState()\n"
                                  "    %1Content(state = state, modifier = modifier)\n}\n\n"
                                  "@Composable\nfun %1Content(state: %1UiState, modifier: Modifier = Modifier) {\n"
                                  "    \x01Text(text = if (state.loading) \"Loading…\" else \"%1\", modifier = modifier)\n}\n\n"
                                  "@Preview(showBackground = true)\n@Composable\nprivate fun %1ContentPreview() {\n%3\n}\n")
                       .arg(base, params, themed(c, base + QStringLiteral("Content(state = %1UiState())").arg(base), QStringLiteral("    ")));
            const QString vmHead = pkg.isEmpty() ? QString() : QStringLiteral("package ") + pkg + QStringLiteral("\n\n");
            r.extraFiles.append({viewModelPath,
                                 vmHead + importsOf({QStringLiteral("androidx.lifecycle.ViewModel"), QStringLiteral("kotlinx.coroutines.flow.MutableStateFlow"),
                                                     QStringLiteral("kotlinx.coroutines.flow.StateFlow"), QStringLiteral("kotlinx.coroutines.flow.asStateFlow")},
                                                    pkg)
                                     + QStringLiteral("data class %1UiState(\n    val loading: Boolean = false,\n)\n\n"
                                                      "class %1ViewModel : ViewModel() {\n    private val _uiState = MutableStateFlow(%1UiState())\n"
                                                      "    val uiState: StateFlow<%1UiState> = _uiState.asStateFlow()\n}\n")
                                           .arg(base)});
            break;
        }
        default: // Activity
            imports << QStringLiteral("android.os.Bundle") << QStringLiteral("androidx.activity.ComponentActivity")
                    << QStringLiteral("androidx.activity.compose.setContent") << QStringLiteral("androidx.activity.enableEdgeToEdge")
                    << QStringLiteral("androidx.compose.foundation.layout.fillMaxSize") << QStringLiteral("androidx.compose.foundation.layout.padding")
                    << m + QStringLiteral("Scaffold");
            code = QStringLiteral("class %1 : ComponentActivity() {\n    override fun onCreate(savedInstanceState: Bundle?) {\n"
                                  "        super.onCreate(savedInstanceState)\n        enableEdgeToEdge()\n        setContent {\n%2\n        }\n    }\n}\n")
                       .arg(fileName, themed(c,
                                             QStringLiteral("Scaffold(modifier = Modifier.fillMaxSize()) { innerPadding ->\n    \x01Text(text = \"%1\", "
                                                            "modifier = Modifier.padding(innerPadding))\n}")
                                                 .arg(base),
                                             QStringLiteral("            ")));
            r.activityClass = pkg.isEmpty() ? fileName : pkg + QLatin1Char('.') + fileName;
            break;
        }
        composeText = importsOf(imports, pkg) + code;
    }

    QString head;
    if (!pkg.isEmpty())
        head = QStringLiteral("package ") + pkg + (java ? QStringLiteral(";\n\n") : QStringLiteral("\n\n"));
    QString body;
    QString caretMarker = QStringLiteral("\x01");
    switch (kind) {
    case Kind::Class: body = QStringLiteral("class %1 {\n    \x01\n}\n"); break;
    case Kind::File: body = QStringLiteral("\x01"); break;
    case Kind::Interface: body = QStringLiteral("interface %1 {\n    \x01\n}\n"); break;
    case Kind::DataClass: body = QStringLiteral("data class %1(\n    val \x01\n)\n"); break;
    case Kind::ValueClass: body = QStringLiteral("@JvmInline\nvalue class %1(val value: \x01)\n"); break;
    case Kind::SealedClass: body = QStringLiteral("sealed class %1 {\n    \x01\n}\n"); break;
    case Kind::SealedInterface: body = QStringLiteral("sealed interface %1 {\n    \x01\n}\n"); break;
    case Kind::EnumClass: body = QStringLiteral("enum class %1 {\n    \x01\n}\n"); break;
    case Kind::Object: body = QStringLiteral("object %1 {\n    \x01\n}\n"); break;
    case Kind::Annotation: body = QStringLiteral("annotation class %1\x01\n"); break;
    case Kind::Composable:
    case Kind::ComposeScreen:
    case Kind::ComposeActivity: break;
    case Kind::JavaClass: body = QStringLiteral("public class %1 {\n    \x01\n}\n"); break;
    case Kind::JavaAbstractClass: body = QStringLiteral("public abstract class %1 {\n    \x01\n}\n"); break;
    case Kind::JavaInterface: body = QStringLiteral("public interface %1 {\n    \x01\n}\n"); break;
    case Kind::JavaRecord: body = QStringLiteral("public record %1(\x01) {\n}\n"); break;
    case Kind::JavaEnum: body = QStringLiteral("public enum %1 {\n    \x01\n}\n"); break;
    case Kind::JavaAnnotation: body = QStringLiteral("public @interface %1 {\n    \x01\n}\n"); break;
    case Kind::JavaException:
        body = QStringLiteral("public class %1 extends RuntimeException {\n\n    public %1(String message) {\n        super(message);\x01\n    }\n}\n");
        break;
    }
    const QString all = compose ? head + composeText : head + body.arg(name);
    const int at = int(all.indexOf(caretMarker));
    const QString before = all.left(at);
    r.caretLine = int(before.count(QLatin1Char('\n')));
    r.caretColumn = int(before.size() - (before.lastIndexOf(QLatin1Char('\n')) + 1));
    r.content = all;
    r.content.remove(caretMarker);
    return r;
}

} // namespace JvmNewFile
