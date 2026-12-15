#pragma once

#include "gradle/BuildDoctor.h"

#include <QDialog>

class QLabel;
class QVBoxLayout;

// Project > Gradle Build Doctor…: the findings of BuildDoctor::examine as cards, most important first. A card offers
// Apply (one gradle.properties line, through MainWindow so it is one undo step), Fix with QODE (a change in the build
// scripts, sent to the chat) and Open (the file and line). Analyze Again reads everything anew.
class BuildDoctorDialog : public QDialog
{
    Q_OBJECT
public:
    explicit BuildDoctorDialog(QWidget *parent = nullptr);
    void setFindings(const QList<BuildDoctor::Finding> &findings, int builds);
    void setNote(const QString &text, bool error = false); // after Apply: what changed, or why not

signals:
    void applyRequested(const BuildDoctor::Finding &finding);
    void fixRequested(const BuildDoctor::Finding &finding);
    void openRequested(const QString &path, int line);
    void refreshRequested();

private:
    QLabel *m_summary;
    QLabel *m_note;
    QWidget *m_cards;
    QVBoxLayout *m_cardLayout;
};
