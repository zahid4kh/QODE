#include "WhatsNewDialog.h"

#include "media/MarkdownView.h"

#include <QCoreApplication>
#include <QDate>
#include <QDialogButtonBox>
#include <QFile>
#include <QLocale>
#include <QRegularExpression>
#include <QVBoxLayout>

WhatsNewDialog::WhatsNewDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("What's New in QODE"));
    QString text;
    QFile f(QStringLiteral(":/changelog"));
    if (f.open(QIODevice::ReadOnly))
        text = QString::fromUtf8(f.readAll());
    auto *view = new MarkdownView(this);
    view->setReadingWidth(760);
    view->showMarkdown(text.isEmpty() ? tr("The release notes are not part of this build.") : markdown(text, QCoreApplication::applicationVersion()));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(view, 1);
    layout->addWidget(buttons);
    resize(780, 620);
}

QString WhatsNewDialog::markdown(const QString &changelog, const QString &current)
{
    static const QRegularExpression head(QStringLiteral("^\\S+ \\(([^)]+)\\)"));
    static const QRegularExpression trailer(QStringLiteral("^ -- .*>\\s+\\w+, (\\d+ \\w+ \\d{4})"));
    QString out;
    QString version;
    QStringList bullets;
    auto flush = [&](const QString &date) {
        if (version.isEmpty())
            return;
        QString title = QStringLiteral("## %1").arg(version);
        if (!date.isEmpty())
            title += QStringLiteral(" · %1").arg(date);
        if (version == current)
            title += QCoreApplication::translate("WhatsNewDialog", " (this version)");
        out += title + QStringLiteral("\n\n");
        for (const QString &b : std::as_const(bullets))
            out += QStringLiteral("- ") + b + QLatin1Char('\n');
        out += QLatin1Char('\n');
        version.clear();
        bullets.clear();
    };
    for (const QString &line : changelog.split(QLatin1Char('\n'))) {
        if (const auto m = head.match(line); m.hasMatch()) {
            flush(QString());
            version = m.captured(1);
        } else if (line.startsWith(QLatin1String("  * "))) {
            bullets << line.mid(4).trimmed();
        } else if (line.startsWith(QLatin1String("    ")) && !bullets.isEmpty()) {
            bullets.last() += QLatin1Char(' ') + line.trimmed(); // a wrapped bullet
        } else if (const auto t = trailer.match(line); t.hasMatch()) {
            const QDate d = QDate::fromString(t.captured(1), QStringLiteral("d MMM yyyy"));
            flush(d.isValid() ? QLocale::system().toString(d, QStringLiteral("d MMMM yyyy")) : t.captured(1));
        }
    }
    flush(QString());
    return out;
}
