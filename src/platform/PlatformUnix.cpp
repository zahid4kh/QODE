#include "platform/Platform.h"

#include <QByteArray>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QList>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <cerrno>
#include <csignal>
#include <cstdio>
#include <unistd.h>

bool Platform::runIfHelper(int, char *[])
{
    return false;
}

void Platform::initProcess()
{
    std::signal(SIGPIPE, SIG_IGN);
}

void Platform::initGui()
{
}

void Platform::setDarkTheme(bool)
{
}

bool Platform::selectInFileManager(const QString &)
{
    return false;
}

QVariant Platform::saveQtDialogState(const QString &)
{
    return {};
}

void Platform::restoreQtDialogState(const QVariant &) {}

namespace {
QString tr(const char *text)
{
    return QCoreApplication::translate("Platform", text);
}

// The Debian package that owns /usr/bin/qode: the one whose doc folder exists (they replace each other).
QString debianPackage()
{
    for (const char *pkg : {"qode-bundled-noweb", "qode-bundled", "qode"})
        if (QFileInfo(QStringLiteral("/usr/share/doc/") + QLatin1String(pkg)).isDir())
            return QLatin1String(pkg);
    return {};
}
} // namespace

QList<Platform::InstalledItem> Platform::installedItems()
{
    QList<InstalledItem> out;
    auto add = [&out](const QString &path, const QString &what) {
        if (QFileInfo::exists(path) || QFileInfo(path).isSymLink())
            out.append({path, what, false});
    };
    const QString program = QCoreApplication::applicationFilePath();
    const QString real = QFileInfo(program).canonicalFilePath();
    if (real.startsWith(QLatin1String("/opt/qode/"))) {
        add(QStringLiteral("/opt/qode"), tr("QODE with its own copy of Qt (qode-bundled package)"));
        add(QStringLiteral("/usr/bin/qode"), tr("Link to /opt/qode/bin/qode, so \"qode\" works in a terminal"));
    } else {
        add(program, real.startsWith(QLatin1String("/usr/")) ? tr("The QODE program") : tr("The QODE program (not installed: run from this folder)"));
    }
    add(QStringLiteral("/usr/bin/qode-remove-lsp"), tr("Command that lists and removes the language servers QODE uses"));
    add(QStringLiteral("/usr/local/bin/qode"), tr("Link to /usr/bin/qode for shells that search /usr/local/bin first"));
    for (const QString &prefix : {QStringLiteral("/usr"), QStringLiteral("/usr/local")}) {
        add(prefix + QStringLiteral("/share/applications/qode.desktop"), tr("Applications-menu entry"));
        const QString icons = prefix + QStringLiteral("/share/icons/hicolor");
        for (const QString &size : QDir(icons).entryList(QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
            for (const char *file : {"qode.png", "qode.svg"})
                add(icons + QLatin1Char('/') + size + QStringLiteral("/apps/") + QLatin1String(file), tr("Icon"));
    }
    add(QStringLiteral("/usr/share/man/man1/qode.1.gz"), tr("Manual page (man qode)"));
    add(QStringLiteral("/usr/share/man/man1/qode-remove-lsp.1.gz"), tr("Manual page (man qode-remove-lsp)"));
    if (const QString pkg = debianPackage(); !pkg.isEmpty())
        add(QStringLiteral("/usr/share/doc/") + pkg, tr("README, copyright and changelog of the %1 package").arg(pkg));
    return out;
}

QString Platform::removalHint()
{
    const QString pkg = debianPackage();
    if (pkg.isEmpty())
        return tr("QODE was not installed from a package here: delete the program yourself, and the folders above to remove "
                  "its data.");
    return tr("<b>sudo apt remove %1</b> removes QODE and, for every user, the QODE-AGENTIC folders above. To keep "
              "them: <b>sudo QODE_KEEP_USER_DATA=1 apt remove %1</b>. JDKs QODE downloaded are kept; delete them yourself "
              "if no project needs them.")
        .arg(pkg);
}

QString Platform::decodeOutput(const QByteArray &bytes)
{
    return QString::fromLocal8Bit(bytes);
}

qint64 Platform::msBeforeMain()
{
    QFile stat(QStringLiteral("/proc/self/stat")), uptime(QStringLiteral("/proc/uptime"));
    if (!stat.open(QIODevice::ReadOnly) || !uptime.open(QIODevice::ReadOnly))
        return -1;
    const QByteArray s = stat.readAll();
    // Fields after the command name "(…)", which may hold spaces; starttime is field 22, the 20th after it.
    const QList<QByteArray> fields = s.mid(s.lastIndexOf(')') + 2).split(' ');
    const long ticks = sysconf(_SC_CLK_TCK);
    if (fields.size() < 20 || ticks <= 0)
        return -1;
    const double started = fields.at(19).toDouble() / ticks;
    const double now = uptime.readAll().split(' ').value(0).toDouble();
    return now > 0 && now >= started ? qint64((now - started) * 1000) : -1;
}

QString Platform::userKey()
{
    return QString::number(::getuid());
}

bool Platform::makeOwnerOnly(QFileDevice &file)
{
    return file.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

bool Platform::makeOwnerOnly(const QString &path)
{
    return QFile::setPermissions(path, QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

bool Platform::replaceSymlink(const QString &target, const QString &link)
{
    const QString tmp = link + QStringLiteral(".new");
    ::unlink(QFile::encodeName(tmp).constData());
    if (::symlink(QFile::encodeName(target).constData(), QFile::encodeName(tmp).constData()) != 0)
        return false;
    if (std::rename(QFile::encodeName(tmp).constData(), QFile::encodeName(link).constData()) != 0) {
        ::unlink(QFile::encodeName(tmp).constData());
        return false;
    }
    return true;
}

bool Platform::removeTree(const QString &path)
{
    return QDir(path).removeRecursively();
}

QString Platform::removeCommandText(const QString &, const QString &shownPath, bool onlyFile)
{
    return (onlyFile ? QStringLiteral("rm %1") : QStringLiteral("rm -rf %1")).arg(shownPath);
}

void Platform::setRemoveCommand(QProcess *process, const QString &path, bool onlyFile)
{
    process->setProgram(QStringLiteral("rm"));
    process->setArguments(onlyFile ? QStringList{QStringLiteral("--"), path} : QStringList{QStringLiteral("-rf"), QStringLiteral("--"), path});
}

bool Platform::setCurrentVersion(const QString &root, const QString &version)
{
    return replaceSymlink(version, root + QStringLiteral("/current"));
}

QString Platform::currentVersion(const QString &root)
{
    const QFileInfo cur(root + QStringLiteral("/current"));
    return cur.isSymLink() ? QFileInfo(cur.symLinkTarget()).fileName() : QString();
}

QString Platform::commandLinkFile(const QString &link)
{
    return link;
}

bool Platform::writeCommandLink(const QString &target, const QString &file)
{
    return replaceSymlink(target, file);
}

QString Platform::commandLinkTarget(const QString &file)
{
    const QFileInfo fi(file);
    return fi.isSymLink() ? fi.symLinkTarget() : QString();
}

void Platform::setUnpackCommand(QProcess *process, const QString &archive, const QString &dir)
{
    process->setProgram(QStringLiteral("tar"));
    process->setArguments({QStringLiteral("-xzf"), archive, QStringLiteral("-C"), dir});
}

QString Platform::osTag()
{
    return QStringLiteral("linux");
}

void Platform::setShellCommand(QProcess *process, const QString &command)
{
    process->setProgram(QStringLiteral("/bin/sh"));
    process->setArguments({QStringLiteral("-c"), command});
}

void Platform::setCommand(QProcess *process, const QString &program, const QStringList &args)
{
    process->setProgram(program);
    process->setArguments(args);
}

QString Platform::wrapperCommand(const QString &dir, const QString &name)
{
    const QFileInfo fi(dir + QLatin1Char('/') + name);
    if (!fi.exists())
        return {};
    return fi.isExecutable() ? QStringLiteral("./") + name : QStringLiteral("sh ") + name;
}

QString Platform::wrapperFile(const QString &dir, const QString &name)
{
    const QString path = dir + QLatin1Char('/') + name;
    return QFileInfo(path).isExecutable() ? path : QString();
}

bool Platform::wrapperNeedsExecBit(const QString &dir, const QString &name)
{
    const QFileInfo fi(dir + QLatin1Char('/') + name);
    return fi.exists() && !fi.isExecutable();
}

QString Platform::venvBinDir()
{
    return QStringLiteral("bin");
}

QString Platform::venvProgram(const QString &venv, const QString &name)
{
    const QFileInfo fi(venv + QStringLiteral("/bin/") + name);
    return fi.exists() && fi.isExecutable() ? fi.absoluteFilePath() : QString();
}

bool Platform::hasExecBit()
{
    return true;
}

QString Platform::invalidFileName(const QString &)
{
    return {};
}

bool Platform::canMakeSymlinks()
{
    return true;
}

bool Platform::watchesBlockRenames()
{
    return false;
}

int Platform::busyFileRetries()
{
    return 0;
}

bool Platform::hiddenByOs(const QFileInfo &)
{
    return false;
}

QString Platform::legacyEncoding()
{
    return QStringLiteral("Latin-1");
}

QString Platform::pathKey(const QString &path)
{
    return path;
}

bool Platform::samePath(const QString &a, const QString &b)
{
    return a == b;
}

bool Platform::isUnder(const QString &path, const QString &root)
{
    if (root.isEmpty())
        return false;
    return path.startsWith(root.endsWith(QLatin1Char('/')) ? root : root + QLatin1Char('/'));
}

QString Platform::uriToPath(const QString &uri)
{
    return QUrl(uri).toLocalFile();
}

QString Platform::pathToUri(const QString &path)
{
    return QUrl::fromLocalFile(path).toString();
}

QString Platform::exeSuffix()
{
    return {};
}

QString Platform::pythonCommand()
{
    return QStringLiteral("python3");
}

QString Platform::pythonInterpreter()
{
    for (const char *name : {"python3", "python"}) {
        const QString onPath = QStandardPaths::findExecutable(QString::fromLatin1(name));
        if (!onPath.isEmpty())
            return onPath;
    }
    for (const char *dir : {"/usr/bin", "/usr/local/bin", "/bin"}) {
        const QFileInfo fi(QString::fromLatin1(dir) + QStringLiteral("/python3"));
        if (fi.isFile() && fi.isExecutable())
            return fi.absoluteFilePath();
    }
    return {};
}

QString Platform::bashProgram()
{
    return QStringLiteral("bash");
}

QString Platform::gitBashExecutable()
{
    return {};
}

bool Platform::hasMsvc()
{
    return false;
}

QMap<QString, QString> Platform::templateValues()
{
    return {};
}

QStringList Platform::qmakeCandidates()
{
    return {};
}

QStringList Platform::qmakeScopes(const QString &)
{
    return {QStringLiteral("unix"),         QStringLiteral("linux"), QStringLiteral("linux-g++"),
            QStringLiteral("linux-g++-64"), QStringLiteral("gcc"),   QStringLiteral("posix")};
}

QString Platform::qmakeRunCommand(const QString &qmake, const QString &, const QString &proRel, const QString &exe)
{
    // A word for sh, quoted only when it needs it.
    const auto word = [](const QString &s) {
        static const QRegularExpression plain(QStringLiteral("^[A-Za-z0-9_./+=:@%-]+$"));
        if (plain.match(s).hasMatch())
            return s;
        QString q = s;
        q.replace(QLatin1Char('\''), QStringLiteral("'\\''"));
        return QLatin1Char('\'') + q + QLatin1Char('\'');
    };
    const QString name = QFileInfo(qmake).fileName();
    const QString run = QDir::isAbsolutePath(exe) ? word(exe) : QStringLiteral("./") + word(exe);
    return QStringLiteral("cd {project} && mkdir -p build && cd build && %1 ../%2 && make -j$(nproc) && %3")
        .arg(name.isEmpty() ? QStringLiteral("qmake6") : name, word(proRel), run);
}

void Platform::killTree(QProcess *process)
{
    if (process)
        process->kill();
}

QString Platform::realPath(const QString &path)
{
    return QFileInfo(path).canonicalFilePath();
}

QList<Platform::JdkPlace> Platform::jdkFolders()
{
    return {};
}

QList<Platform::JdkPlace> Platform::jdkHomes()
{
    return {};
}

QString Platform::androidSdkDefaultDir()
{
    return QDir::homePath() + QStringLiteral("/Android/Sdk");
}

QStringList Platform::androidSdkDirs()
{
    const QString dir = androidSdkDefaultDir();
    return QFileInfo(dir).isDir() ? QStringList{dir} : QStringList{};
}

QString Platform::androidNoPermissionsHint()
{
    return QCoreApplication::translate("Platform",
                                       "Linux needs a udev rule for the device (Debian / Ubuntu: sudo apt install "
                                       "android-sdk-platform-tools-common) and the user in the plugdev group; then unplug "
                                       "and plug in the device again.");
}

QString Platform::androidNoDeviceHint()
{
    return {};
}

QString Platform::emulatorAccelerationHint()
{
    return QCoreApplication::translate("Platform",
                                       "The emulator needs KVM: turn on virtualization (VT-x / AMD-V) in the firmware "
                                       "settings and add the user to the kvm group (sudo usermod -aG kvm $USER, then log in again).");
}

void Platform::setNoConsole(QProcess *)
{
}

QString Platform::androidStudioConfigRoot()
{
    QString config = qEnvironmentVariable("XDG_CONFIG_HOME");
    if (config.isEmpty())
        config = QDir::homePath() + QStringLiteral("/.config");
    return config + QStringLiteral("/Google");
}

QStringList Platform::systemIncludeDirs()
{
    static const QStringList dirs = [] {
        QStringList out;
        // The newest numbered folder below `parent` ("/usr/include/c++/13"), with `suffix` appended.
        auto newest = [](const QString &parent) {
            int best = -1;
            QString found;
            for (const QString &v : QDir(parent).entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                const int n = v.section(QLatin1Char('.'), 0, 0).toInt();
                if (n > best) {
                    best = n;
                    found = parent + QLatin1Char('/') + v;
                }
            }
            return found;
        };
        const QString cxx = newest(QStringLiteral("/usr/include/c++"));
        if (!cxx.isEmpty())
            out << cxx;
        for (const QString &arch : QDir(QStringLiteral("/usr/include")).entryList({QStringLiteral("*-linux-gnu*")}, QDir::Dirs)) {
            const QString archDir = QStringLiteral("/usr/include/") + arch;
            const QString archCxx = newest(archDir + QStringLiteral("/c++"));
            if (!archCxx.isEmpty())
                out << archCxx;
            out << archDir;
        }
        out << QStringLiteral("/usr/local/include") << QStringLiteral("/usr/include");
        QStringList existing;
        for (const QString &d : std::as_const(out))
            if (QFileInfo(d).isDir())
                existing << d;
        return existing;
    }();
    return dirs;
}

QString Platform::gitExecutable()
{
    return QStandardPaths::findExecutable(QStringLiteral("git"));
}

QStringList Platform::extraBinDirs()
{
    return {};
}

QStringList Platform::languageServerDirs()
{
    return {};
}

QList<Platform::Shell> Platform::terminalShells()
{
    return {};
}

QList<Platform::ChatShell> Platform::chatShells()
{
    return {{QStringLiteral("bash"), QStringLiteral("bash"), QStringLiteral("bash"), QStringLiteral("/bin/bash")}};
}

Platform::ChatShell Platform::chatShell(const QString &)
{
    return chatShells().constFirst();
}

void Platform::setChatShellCommand(QProcess *process, const ChatShell &shell, const QString &command)
{
    process->setProgram(shell.program);
    process->setArguments({QStringLiteral("-c"), command});
}

QString Platform::fromShellPath(const QString &path)
{
    return path;
}

QString Platform::processCwd(qint64 pid)
{
    return pid > 0 ? QFileInfo(QStringLiteral("/proc/%1/cwd").arg(pid)).symLinkTarget() : QString();
}

bool Platform::processAlive(qint64 pid)
{
    return pid > 0 && (::kill(pid_t(pid), 0) == 0 || errno == EPERM);
}

bool Platform::shellInForeground(qint64 pid)
{
    if (pid <= 0)
        return false;
    QFile f(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!f.open(QIODevice::ReadOnly))
        return false;
    // "pid (comm) state ppid pgrp session tty_nr tpgid ...": comm may hold spaces, so split after the last ')'.
    const QByteArray stat = f.readAll();
    const QList<QByteArray> fields = stat.mid(stat.lastIndexOf(')') + 2).split(' ');
    return fields.size() > 5 && fields.at(2).toLongLong() == fields.at(5).toLongLong();
}

void Platform::restartSelf()
{
    QProcess::startDetached(QStringLiteral("/bin/sh"),
                            {QStringLiteral("-c"), QStringLiteral("sleep 1; exec \"$0\""), QCoreApplication::applicationFilePath()});
}
