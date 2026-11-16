#include "CargoProject.h"

#include "platform/Platform.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QProcessEnvironment>
#include <QRegularExpression>
#include <QStandardPaths>

namespace {

// Rust programs in a folder: x.rs and x/main.rs (src/bin, examples).
QStringList targetsIn(const QDir &dir)
{
    QStringList out;
    if (!dir.exists())
        return out;
    for (const QFileInfo &fi : dir.entryInfoList(QDir::Files | QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name)) {
        if (fi.isFile() && fi.suffix() == QLatin1String("rs"))
            out << fi.completeBaseName();
        else if (fi.isDir() && QFileInfo::exists(fi.absoluteFilePath() + QStringLiteral("/main.rs")))
            out << fi.fileName();
    }
    return out;
}

} // namespace

CargoProject CargoProject::detect(const QString &root)
{
    CargoProject c;
    QFile f(QDir(root).filePath(QStringLiteral("Cargo.toml")));
    if (root.isEmpty() || !f.open(QIODevice::ReadOnly))
        return c;
    c.m_valid = true;

    // Just enough TOML: section headers and `key = "value"` lines.
    static const QRegularExpression keyValue(QStringLiteral(R"(^([A-Za-z0-9_-]+)\s*=\s*"([^"]*)\")"));
    QString section, defaultRun;
    bool hasPackage = false;
    QStringList bins;
    for (const QString &raw : QString::fromUtf8(f.readAll()).split(QLatin1Char('\n'))) {
        const QString line = raw.trimmed();
        if (line.startsWith(QLatin1Char('['))) {
            section = line;
            hasPackage = hasPackage || line == QLatin1String("[package]");
            c.m_workspace = c.m_workspace || line == QLatin1String("[workspace]");
            continue;
        }
        const auto m = keyValue.match(line);
        if (!m.hasMatch())
            continue;
        if (section == QLatin1String("[package]") && m.captured(1) == QLatin1String("name"))
            c.m_name = m.captured(2);
        else if (section == QLatin1String("[package]") && m.captured(1) == QLatin1String("default-run"))
            defaultRun = m.captured(2);
        else if (section == QLatin1String("[[bin]]") && m.captured(1) == QLatin1String("name") && !bins.contains(m.captured(2)))
            bins << m.captured(2);
    }
    c.m_workspace = c.m_workspace && !hasPackage;
    if (c.m_name.isEmpty())
        c.m_name = c.m_workspace ? QStringLiteral("workspace") : QFileInfo(root).fileName();

    const QDir dir(root);
    if (hasPackage && QFileInfo::exists(dir.filePath(QStringLiteral("src/main.rs"))) && !bins.contains(c.m_name))
        bins.prepend(c.m_name);
    for (const QString &b : targetsIn(QDir(dir.filePath(QStringLiteral("src/bin")))))
        if (!bins.contains(b))
            bins << b;

    if (c.m_workspace) {
        c.m_configs.append({QStringLiteral("Run (cargo run)"), QStringLiteral("cargo run")});
    } else if (bins.size() == 1 || (!defaultRun.isEmpty() && bins.contains(defaultRun))) {
        c.m_configs.append({QStringLiteral("Run (cargo run)"), QStringLiteral("cargo run")});
        c.m_configs.append({QStringLiteral("Run optimised (cargo run --release)"), QStringLiteral("cargo run --release")});
    }
    if (bins.size() > 1)
        for (const QString &b : std::as_const(bins))
            c.m_configs.append({QStringLiteral("Run binary %1").arg(b), QStringLiteral("cargo run --bin %1").arg(b)});
    // A library alone has nothing to run: its tests come first, then the examples.
    const bool testsFirst = !c.m_workspace && bins.isEmpty();
    if (testsFirst)
        c.m_configs.append({QStringLiteral("Run tests (cargo test)"), QStringLiteral("cargo test")});
    for (const QString &e : targetsIn(QDir(dir.filePath(QStringLiteral("examples")))))
        c.m_configs.append({QStringLiteral("Run example %1").arg(e), QStringLiteral("cargo run --example %1").arg(e)});
    if (!testsFirst)
        c.m_configs.append({QStringLiteral("Run tests (cargo test)"), QStringLiteral("cargo test")});
    c.m_configs.append({QStringLiteral("Check (cargo check)"), QStringLiteral("cargo check")});
    c.m_configs.append({QStringLiteral("Lint (cargo clippy)"), QStringLiteral("cargo clippy")});
    c.m_configs.append({QStringLiteral("Build (cargo build)"), QStringLiteral("cargo build")});
    c.m_configs.append({QStringLiteral("Build release (cargo build --release)"), QStringLiteral("cargo build --release")});
    return c;
}

QString CargoProject::cargoExecutable()
{
    const QString onPath = QStandardPaths::findExecutable(QStringLiteral("cargo"));
    if (!onPath.isEmpty())
        return onPath;
    QStringList dirs;
    const QString home = QProcessEnvironment::systemEnvironment().value(QStringLiteral("CARGO_HOME"));
    if (!home.isEmpty())
        dirs << home + QStringLiteral("/bin");
    dirs << QDir::homePath() + QStringLiteral("/.cargo/bin");
    for (const QString &d : std::as_const(dirs)) {
        const QFileInfo fi(d + QStringLiteral("/cargo") + Platform::exeSuffix());
        if (fi.isFile() && fi.isExecutable())
            return fi.absoluteFilePath();
    }
    return {};
}

bool CargoProject::cargoOnPath()
{
    return !QStandardPaths::findExecutable(QStringLiteral("cargo")).isEmpty();
}

QString CargoProject::rustcVersion()
{
    static bool done = false;
    static QString version;
    if (done)
        return version;
    done = true;
    QString rustc;
    if (const QString cargo = cargoExecutable(); !cargo.isEmpty()) {
        const QFileInfo next(QFileInfo(cargo).absolutePath() + QStringLiteral("/rustc") + Platform::exeSuffix());
        if (next.isFile())
            rustc = next.absoluteFilePath();
    }
    if (rustc.isEmpty())
        rustc = QStandardPaths::findExecutable(QStringLiteral("rustc"));
    if (rustc.isEmpty())
        return version;
    QProcess p;
    p.setStandardInputFile(QProcess::nullDevice());
    p.start(rustc, {QStringLiteral("--version")});
    // rustup's proxy may install the toolchain on first use: give it a moment, never hang the dialog for long.
    if (!p.waitForFinished(8000) || p.exitCode() != 0) {
        p.kill();
        p.waitForFinished(1000);
        return version;
    }
    static const QRegularExpression re(QStringLiteral(R"(rustc\s+(\d+\.\d+\.\d+))"));
    const auto m = re.match(Platform::decodeOutput(p.readAllStandardOutput()));
    if (m.hasMatch())
        version = m.captured(1);
    return version;
}
