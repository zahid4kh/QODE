#include "debug/DebugAdapters.h"

#include "platform/Platform.h"

#include <QDateTime>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QJsonArray>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>

#include <algorithm>

namespace DebugAdapters {
namespace {

// What `program args` printed (stdout and stderr), "" when it did not run within 5 s.
QString runQuick(const QString &program, const QStringList &args)
{
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    Platform::setCommand(&p, program, args);
    p.start();
    if (!p.waitForFinished(5000)) {
        Platform::killTree(&p);
        return {};
    }
    return Platform::decodeOutput(p.readAll());
}

QString findTool(const QStringList &names)
{
    QStringList dirs = Platform::languageServerDirs();
    for (const QString &name : names) {
        QString path = QStandardPaths::findExecutable(name);
        if (path.isEmpty() && !dirs.isEmpty())
            path = QStandardPaths::findExecutable(name, dirs);
        if (!path.isEmpty())
            return path;
    }
    return {};
}

// lldb-dap as the LLVM packages install it: lldb-dap, lldb-dap-19 …, /usr/lib/llvm-19/bin/lldb-dap (newest first).
QString findLldbDap()
{
    QStringList names{QStringLiteral("lldb-dap")};
    for (int v = 30; v >= 14; --v)
        names << QStringLiteral("lldb-dap-%1").arg(v);
    names << QStringLiteral("lldb-vscode");
    for (int v = 17; v >= 10; --v)
        names << QStringLiteral("lldb-vscode-%1").arg(v);
    if (QString found = findTool(names); !found.isEmpty())
        return found;
    const QDir llvm(QStringLiteral("/usr/lib"));
    QStringList folders = llvm.entryList({QStringLiteral("llvm-*")}, QDir::Dirs, QDir::Name);
    std::sort(folders.begin(), folders.end(), [](const QString &a, const QString &b) { return a.mid(5).toInt() > b.mid(5).toInt(); });
    for (const QString &f : std::as_const(folders))
        for (const QString &n : {QStringLiteral("lldb-dap"), QStringLiteral("lldb-vscode")})
            if (QFileInfo(llvm.filePath(f + QStringLiteral("/bin/") + n)).isExecutable())
                return llvm.filePath(f + QStringLiteral("/bin/") + n);
    return {};
}

QString nativeInstallHint()
{
#ifdef Q_OS_WIN
    return QObject::tr("Install LLVM (it brings lldb-dap) from https://github.com/llvm/llvm-project/releases, or GDB 14+ with MSYS2: "
                       "pacman -S mingw-w64-ucrt-x86_64-gdb");
#else
    return QObject::tr("Install GDB 14 or newer from your distribution (Debian / Ubuntu: sudo apt install gdb), or LLVM's lldb-dap "
                       "(sudo apt install lldb)");
#endif
}

} // namespace

Found native()
{
    static bool done = false;
    static Found cached;
    if (done)
        return cached;
    done = true;
    Found f;
    f.install = nativeInstallHint();
    QString tooOld;
    if (const QString gdb = findTool({QStringLiteral("gdb")}); !gdb.isEmpty()) {
        const QString first = runQuick(gdb, {QStringLiteral("--version")}).section(QLatin1Char('\n'), 0, 0);
        static const QRegularExpression ver(QStringLiteral("(\\d+)\\.(\\d+)"));
        int major = 0;
        QString version;
        for (auto it = ver.globalMatch(first); it.hasNext();) { // the last number on the line: "GNU gdb (Ubuntu 15.1-1…) 15.1"
            const QRegularExpressionMatch m = it.next();
            major = m.captured(1).toInt();
            version = m.captured(0);
        }
        if (major >= 14) {
            f.id = QStringLiteral("gdb");
            f.name = QStringLiteral("GDB %1").arg(version);
            f.program = gdb;
            // No debuginfod: a debug run never downloads (gdb would ask, and the answer is always no without a terminal).
            f.args = {QStringLiteral("--quiet"), QStringLiteral("-iex"), QStringLiteral("set debuginfod enabled off"), QStringLiteral("-i"),
                      QStringLiteral("dap")};
            cached = f;
            return f;
        }
        if (major > 0)
            tooOld = QObject::tr("GDB %1 is too old: debugging needs GDB 14 or newer").arg(version);
    }
    if (const QString dap = findLldbDap(); !dap.isEmpty()) {
        f.id = QStringLiteral("lldb-dap");
        f.name = QFileInfo(dap).completeBaseName();
        f.program = dap;
        cached = f;
        return f;
    }
    f.problem = tooOld.isEmpty() ? QObject::tr("No debugger found: neither GDB 14+ nor lldb-dap is installed") : tooOld;
    cached = f;
    return f;
}

Found python(const QString &interpreter)
{
    static QHash<QString, Found> cache;
    const QString key = interpreter + QLatin1Char('|') + QString::number(QFileInfo(interpreter).lastModified().toMSecsSinceEpoch());
    if (auto it = cache.constFind(key); it != cache.cend() && it->ok())
        return *it; // a missing debugpy is looked for again: the user may have installed it meanwhile
    Found f;
    f.install = QStringLiteral("%1 -m pip install debugpy").arg(interpreter);
    if (interpreter.isEmpty() || !QFileInfo(interpreter).exists()) {
        f.problem = QObject::tr("No Python interpreter found");
        return f;
    }
    const QString out = runQuick(interpreter, {QStringLiteral("-c"), QStringLiteral("import debugpy; print(debugpy.__version__)")}).trimmed();
    static const QRegularExpression ver(QStringLiteral("^\\d+\\.\\d+"));
    if (!ver.match(out).hasMatch()) {
        f.problem = QObject::tr("debugpy is not installed in %1").arg(QDir::toNativeSeparators(interpreter));
        return f;
    }
    f.id = QStringLiteral("debugpy");
    f.name = QStringLiteral("debugpy %1").arg(out);
    f.program = interpreter;
    f.args = {QStringLiteral("-m"), QStringLiteral("debugpy.adapter")};
    cache.insert(key, f);
    return f;
}

DapLaunch nativeLaunch(const Found &adapter, const QString &program, const QStringList &args, const QString &workDir)
{
    DapLaunch l;
    l.adapter = adapter.program;
    l.adapterArgs = adapter.args;
    l.adapterId = adapter.id;
    l.workDir = workDir;
    l.launch = QJsonObject{{"program", program}, {"args", QJsonArray::fromStringList(args)}, {"cwd", workDir}};
    if (adapter.id == QLatin1String("gdb")) {
        // The program's symbols loaded from the start, so breakpoints (set before launch, see DebugSession::startDap)
        // resolve at once instead of staying pending.
        l.adapterArgs << program;
        l.launch.insert("stopAtBeginningOfMainSubprogram", false);
    } else {
        l.launch.insert("stopOnEntry", false);
    }
    return l;
}

DapLaunch pythonLaunch(const Found &adapter, const QString &interpreter, const QString &script, bool module, const QStringList &args,
                       const QString &workDir)
{
    DapLaunch l;
    l.adapter = adapter.program;
    l.adapterArgs = adapter.args;
    l.adapterId = adapter.id;
    l.workDir = workDir;
    l.launch = QJsonObject{{"name", "QODE"}, {"type", "python"}, {"request", "launch"}, {module ? "module" : "program", script},
                           {"args", QJsonArray::fromStringList(args)}, {"cwd", workDir}, {"python", QJsonArray{interpreter}},
                           {"justMyCode", true}, {"console", "internalConsole"}, {"redirectOutput", true}};
    return l;
}

DapLaunch pythonAttach(const Found &adapter, int port, const QString &workDir)
{
    DapLaunch l;
    l.adapter = adapter.program;
    l.adapterArgs = adapter.args;
    l.adapterId = adapter.id;
    l.workDir = workDir;
    l.attach = true;
    l.connectPort = port; // `debugpy --listen` started its own adapter there: talk to it directly
    l.launch = QJsonObject{{"name", "QODE"}, {"type", "python"}, {"request", "attach"},
                           {"connect", QJsonObject{{"host", "127.0.0.1"}, {"port", port}}}, {"justMyCode", true}};
    return l;
}

QString languageOf(const QString &path)
{
    const QString suffix = QFileInfo(path).suffix().toLower();
    static const QStringList jvm{"kt", "java", "kts"};
    static const QStringList native{"c", "cc", "cpp", "cxx", "c++", "h", "hh", "hpp", "hxx", "inl", "rs"};
    if (jvm.contains(suffix))
        return QStringLiteral("jvm");
    if (native.contains(suffix))
        return QStringLiteral("native");
    if (suffix == QLatin1String("py"))
        return QStringLiteral("python");
    return {};
}

bool isNativeProject(const QString &root)
{
    if (root.isEmpty())
        return false;
    const QDir dir(root);
    for (const char *name : {"Cargo.toml", "CMakeLists.txt", "Makefile", "makefile", "GNUmakefile", "meson.build"})
        if (dir.exists(QLatin1String(name)))
            return true;
    return !dir.entryList({QStringLiteral("*.pro")}, QDir::Files).isEmpty();
}

namespace {
bool isProgram(const QFileInfo &fi)
{
    if (!fi.isFile())
        return false;
    const QString suffix = Platform::exeSuffix();
    if (!suffix.isEmpty())
        return fi.fileName().endsWith(suffix, Qt::CaseInsensitive);
    if (!fi.isExecutable() || fi.fileName().contains(QLatin1String(".so")))
        return false;
    QFile f(fi.filePath());
    return f.open(QIODevice::ReadOnly) && f.read(4) == QByteArray("\x7f" "ELF", 4);
}

void collectPrograms(const QString &dir, int depth, QList<QFileInfo> *out)
{
    const QFileInfoList entries = QDir(dir).entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &fi : entries) {
        if (fi.isDir()) {
            static const QStringList skip{"CMakeFiles", "deps", "incremental", "build", ".fingerprint", ".git", "node_modules"};
            if (depth > 0 && !fi.isSymLink() && !skip.contains(fi.fileName()) && !fi.fileName().endsWith(QLatin1String(".dSYM")))
                collectPrograms(fi.filePath(), depth - 1, out);
        } else if (out->size() < 200 && isProgram(fi)) {
            out->append(fi);
        }
    }
}
} // namespace

QStringList programCandidates(const QString &root, const QString &sourceFile)
{
    QList<QFileInfo> found;
    if (!root.isEmpty()) {
        const QFileInfoList top = QDir(root).entryInfoList(QDir::Dirs | QDir::Files | QDir::NoDotAndDotDot);
        for (const QFileInfo &fi : top) {
            const QString name = fi.fileName();
            if (fi.isDir() && (name.startsWith(QLatin1String("build")) || name.startsWith(QLatin1String("cmake-build-")) || name == QLatin1String("out")
                               || name == QLatin1String("bin")))
                collectPrograms(fi.filePath(), 3, &found);
            else if (fi.isFile() && isProgram(fi))
                found.append(fi);
        }
        collectPrograms(root + QStringLiteral("/target/debug"), 0, &found);
    }
    if (!sourceFile.isEmpty() && (root.isEmpty() || QFileInfo(sourceFile).absolutePath() != QFileInfo(root).absoluteFilePath()))
        collectPrograms(QFileInfo(sourceFile).absolutePath(), 0, &found);
    std::sort(found.begin(), found.end(), [](const QFileInfo &a, const QFileInfo &b) { return a.lastModified() > b.lastModified(); });
    QStringList out;
    for (const QFileInfo &fi : std::as_const(found))
        if (!out.contains(fi.absoluteFilePath()))
            out << fi.absoluteFilePath();
    return out.mid(0, 12);
}

} // namespace DebugAdapters
