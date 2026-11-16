#pragma once

#include <QList>
#include <QString>
#include <QStringList>

// Recognises Rust projects built with Cargo (a Cargo.toml at the root: a package or a workspace) and proposes the
// commands that run, test and build them: cargo run (--bin x when there are several binaries), the examples, cargo
// test / check / build / clippy. Also finds cargo and rustc for the New Project dialog. Nothing is written into the
// project.
class CargoProject
{
public:
    struct Config {
        QString name;    // e.g. "Run (cargo run)"
        QString command; // shell command, run from the project root
    };

    static CargoProject detect(const QString &root);

    bool isValid() const { return m_valid; }
    // Runnable configurations first, then test / build helpers.
    const QList<Config> &configs() const { return m_configs; }
    QString runCommand() const { return m_configs.isEmpty() ? QString() : m_configs.first().command; }
    // The package name, or "workspace" for a virtual workspace.
    QString name() const { return m_name; }
    bool isWorkspace() const { return m_workspace; }

    // cargo: on PATH, else in $CARGO_HOME/bin or ~/.cargo/bin (where rustup puts it; a desktop session may not have it
    // on PATH yet). Empty when there is none.
    static QString cargoExecutable();
    // Whether cargo is on QODE's own PATH (and so on the PATH of the terminals it opens).
    static bool cargoOnPath();
    // "1.91.0" from rustc --version (rustc next to cargo, else on PATH); empty when unknown. Asked once per QODE process.
    static QString rustcVersion();

private:
    QList<Config> m_configs;
    QString m_name;
    bool m_workspace = false;
    bool m_valid = false;
};
