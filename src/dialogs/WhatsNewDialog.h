#pragma once

#include <QDialog>

// Help > What's New in QODE: the release notes from packaging/changelog (bundled in the resources), the running
// version first. No network: the text is the copy built into this binary. See dev-docs/app.md.
class WhatsNewDialog : public QDialog
{
    Q_OBJECT
public:
    explicit WhatsNewDialog(QWidget *parent = nullptr);

    // The Debian changelog as Markdown: one section per version ("2.3.0 · 2 December 2026"), its bullets as a list; the
    // version given first is marked as this one. Maintainer lines are left out.
    static QString markdown(const QString &changelog, const QString &current);
};
