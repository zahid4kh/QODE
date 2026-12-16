#pragma once

#include <QColor>
#include <QJsonObject>
#include <QList>
#include <QString>

#include "git/GitTypes.h"

// Colour palette shared by the widget stylesheet, editor and highlighter.
struct Theme {
    QString name;      // display name
    bool dark = true;  // base kind: picks icon variants and a few contrast tweaks
    QColor frame, window, panel, editorBg, editorFg, gutterBg, gutterFg, gutterActiveFg;
    QColor currentLine, selection, border, accent, textMuted;
    QColor keyword, type, string, comment, number, preprocessor, function, tag, attribute;
    QColor variable, property, parameter, constant; // only used where a language server sends semantic tokens
    QColor termBg, termFg;
    QColor gitAdded, gitModified, gitDeleted, gitUntracked, gitRenamed, gitConflict, gitIgnored;
    QColor diffAddBg, diffDelBg, diffFillBg;
    QColor success, warning, danger, idle; // status dots, errors
    QColor findMatchBg;
    QColor brandGemini{0x4c, 0x8d, 0xf6}, brandClaude{0xd9, 0x77, 0x57}; // provider logos in the agent's model picker
    QColor brandAndroid{0x3d, 0xdc, 0x84}; // the Android robot (Google's brand green) in the status bar and the SDK dialog
    QColor agentBg, agentPanel, agentInput, agentBorder; // the agent view: a slightly darker tone than the rest of the window
    QColor ansi[16];                       // terminal palette

    // One editable colour: the JSON key, the label and section shown in the theme editor, and its member.
    struct Field {
        const char *key;
        const char *label;
        const char *group;
        QColor &(*ref)(Theme &);
    };
    static const QList<Field> &fields();

    QJsonObject toJson() const;
    // Colours missing from the object come from the base theme ("dark" unless it says "light").
    static Theme fromJson(const QJsonObject &obj);

    static Theme dark_();
    static Theme light_();
    static Theme darcula_();
    static Theme monoDark_();
    static Theme monoLight_();
    static Theme byName(const QString &name);

    // This theme as the agent view paints it: window / panel / editorBg / border replaced by the agent colours, so
    // the agent's widgets keep their usual roles and still stand out from the editor side.
    Theme agentView() const;

    QColor gitColor(GitKind kind) const;
    QColor onAccent() const { return dark ? window : QColor(Qt::white); } // text on accent-filled buttons
    // A surface `amount` (0..1) above the editor background: towards editorFg in dark themes, towards white in light
    // ones (the welcome page's cards and chips). blend(a, b, t) is the colour t of the way from a to b.
    QColor raised(qreal amount) const { return blend(editorBg, dark ? editorFg : QColor(Qt::white), amount); }
    static QColor blend(const QColor &a, const QColor &b, qreal t)
    {
        return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t),
                                float(a.blueF() + (b.blueF() - a.blueF()) * t), float(a.alphaF() + (b.alphaF() - a.alphaF()) * t));
    }
    // Claude Code's brand colour: its top bar button and send button keep it in every theme, unlike brandClaude.
    static QColor claudeCode() { return QColor(0xd9, 0x77, 0x57); }
    QString styleSheet() const;
    // Rules for widgets inside dialogs, added after styleSheet(): rounder, roomier fields, buttons and lists, a chevron
    // (`chevronFile`: a PNG, the style sheet cannot recolour an SVG) and a drop-down list that opens under the box.
    // Also QODE's own check box / radio button indicators, everywhere (`checkFile`: the tick, a PNG in onAccent()):
    // the style's own were hard to see on dark backgrounds.
    QString dialogStyleSheet(const QString &chevronFile, const QString &chevronUpFile, const QString &checkFile) const;
};
