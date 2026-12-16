#include "Theme.h"

#include "ThemeManager.h"

#include <QJsonValue>

Theme Theme::dark_()
{
    Theme t;
    t.name = QStringLiteral("Dark");
    t.dark = true;
    t.frame = "#13100d";
    t.window = "#1b1714";
    t.panel = "#221d19";
    t.editorBg = "#1e1a16";
    t.editorFg = "#e2d7c9";
    t.gutterBg = "#1e1a16";
    t.gutterFg = "#655a4d";
    t.gutterActiveFg = "#e2d7c9";
    t.currentLine = "#2a241e";
    t.selection = "#4d3a2a";
    t.border = "#0d0b09";
    t.accent = "#c98a4b";
    t.textMuted = "#a09384";
    t.keyword = "#e07b67";
    t.type = "#e6c07b";
    t.string = "#a9bf74";
    t.comment = "#8a776b";
    t.number = "#d08f4f";
    t.preprocessor = "#d96b5f";
    t.function = "#f2a578";
    t.tag = "#e07b67";
    t.attribute = "#d08f4f";
    t.variable = "#e2d7c9";
    t.property = "#d98a80";
    t.parameter = "#e3b48a";
    t.constant = "#8fbfa8";
    t.termBg = "#17130f";
    t.termFg = "#d9ccc2";
    t.gitAdded = "#9cc27a";
    t.gitModified = "#e2b86d";
    t.gitDeleted = "#d96b5f";
    t.gitUntracked = "#b6d08a";
    t.gitRenamed = "#8fbfa8";
    t.gitConflict = "#f07a6b";
    t.gitIgnored = "#6b5f54";
    t.diffAddBg = "#25301d";
    t.diffDelBg = "#45231c";
    t.diffFillBg = "#241f1a";
    t.success = "#8fcf6f";
    t.warning = "#e5b94e";
    t.danger = "#f07a6b";
    t.idle = "#776b60";
    t.findMatchBg = "#5e4520";
    t.agentBg = "#16130f";
    t.agentPanel = "#231e19";
    t.agentInput = "#1b1713";
    t.agentBorder = "#3a3128";
    // Warm terminal colours: blue and magenta are a muted sage and a dusty rose, as nothing in this theme is blue.
    static const char *ansi[16] = {"#3a322b", "#d96b5f", "#a9bf74", "#e6c07b", "#8aa9a4", "#d4849a", "#93c4a7", "#d9ccc2",
                                   "#6b5f54", "#f07a6b", "#bcd38a", "#f2d38f", "#a2c0ba", "#e39cb0", "#a9d6bb", "#fbf4ec"};
    for (int i = 0; i < 16; ++i)
        t.ansi[i] = QColor(QLatin1String(ansi[i]));
    return t;
}

Theme Theme::light_()
{
    Theme t;
    t.name = QStringLiteral("Light");
    t.dark = false;
    t.frame = "#dcdce1";
    t.window = "#f0f0f2";
    t.panel = "#f7f7f9";
    t.editorBg = "#fafafa";
    t.editorFg = "#383a42";
    t.gutterBg = "#fafafa";
    t.gutterFg = "#a0a1a7";
    t.gutterActiveFg = "#383a42";
    t.currentLine = "#efefef";
    t.selection = "#c9d0dc";
    t.border = "#d4d4d8";
    t.accent = "#4078f2";
    t.textMuted = "#7a7c85";
    t.keyword = "#a626a4";
    t.type = "#c18401";
    t.string = "#50a14f";
    t.comment = "#a0a1a7";
    t.number = "#986801";
    t.preprocessor = "#e45649";
    t.function = "#4078f2";
    t.tag = "#e45649";
    t.attribute = "#986801";
    t.variable = "#383a42";
    t.property = "#e45649";
    t.parameter = "#b76b01";
    t.constant = "#0184bc";
    t.termBg = "#ffffff";
    t.termFg = "#383a42";
    t.gitAdded = "#2e7d32";
    t.gitModified = "#946a00";
    t.gitDeleted = "#c0392b";
    t.gitUntracked = "#1e8e4e";
    t.gitRenamed = "#0e7c86";
    t.gitConflict = "#d32f2f";
    t.gitIgnored = "#a0a1a7";
    t.diffAddBg = "#dff3e2";
    t.diffDelBg = "#fbe0e0";
    t.diffFillBg = "#ececef";
    t.success = "#1a8f3c";
    t.warning = "#b07d0a";
    t.danger = "#c42b2b";
    t.idle = "#a0a4ab";
    t.findMatchBg = "#f5e08a";
    t.agentBg = "#e4e4e8";
    t.agentPanel = "#ececf0";
    t.agentInput = "#f3f3f5";
    t.agentBorder = "#c9c9cf";
    static const char *ansi[16] = {"#383a42", "#e45649", "#50a14f", "#c18401", "#4078f2", "#a626a4", "#0184bc", "#a0a1a7",
                                   "#4f525e", "#e45649", "#50a14f", "#c18401", "#4078f2", "#a626a4", "#0184bc", "#ffffff"};
    for (int i = 0; i < 16; ++i)
        t.ansi[i] = QColor(QLatin1String(ansi[i]));
    return t;
}


Theme Theme::monoDark_()
{
    Theme t;
    t.name = QStringLiteral("Monochrome Dark");
    t.dark = true;
    t.frame = "#0c0c0c";
    t.window = "#161616";
    t.panel = "#1b1b1b";
    t.editorBg = "#121212";
    t.editorFg = "#d4d4d4";
    t.gutterBg = "#121212";
    t.gutterFg = "#555555";
    t.gutterActiveFg = "#d4d4d4";
    t.currentLine = "#1c1c1c";
    t.selection = "#3a3a3a";
    t.border = "#262626";
    t.accent = "#e6e6e6";
    t.textMuted = "#8a8a8a";
    t.keyword = "#c678dd";
    t.type = "#e5c07b";
    t.string = "#98c379";
    t.comment = "#5c6370";
    t.number = "#d19a66";
    t.preprocessor = "#e06c75";
    t.function = "#61afef";
    t.tag = "#e06c75";
    t.attribute = "#d19a66";
    t.variable = "#d4d4d4";
    t.property = "#e06c75";
    t.parameter = "#d8a46c";
    t.constant = "#56b6c2";
    t.termBg = "#0e0e0e";
    t.termFg = "#cccccc";
    t.gitAdded = "#b5b5b5";
    t.gitModified = "#9a9a9a";
    t.gitDeleted = "#7a7a7a";
    t.gitUntracked = "#c8c8c8";
    t.gitRenamed = "#adadad";
    t.gitConflict = "#f0f0f0";
    t.gitIgnored = "#555555";
    t.diffAddBg = "#262626";
    t.diffDelBg = "#1a1a1a";
    t.diffFillBg = "#171717";
    t.success = "#d0d0d0";
    t.warning = "#a0a0a0";
    t.danger = "#ffffff";
    t.idle = "#5a5a5a";
    t.findMatchBg = "#4d4d4d";
    t.agentBg = "#0e0e0e";
    t.agentPanel = "#171717";
    t.agentInput = "#121212";
    t.agentBorder = "#242424";
    t.brandGemini = "#d0d0d0";
    t.brandClaude = "#d0d0d0";
    t.brandAndroid = "#d0d0d0";
    static const char *ansi[16] = {"#3f4451", "#e06c75", "#98c379", "#e5c07b", "#61afef", "#c678dd", "#56b6c2", "#abb2bf", "#5c6370", "#ef7a85", "#a9d98a", "#f0d08b", "#72bfff", "#d689ee", "#67c7d3", "#ffffff"};
    for (int i = 0; i < 16; ++i)
        t.ansi[i] = QColor(QLatin1String(ansi[i]));
    return t;
}

Theme Theme::monoLight_()
{
    Theme t;
    t.name = QStringLiteral("Monochrome Light");
    t.dark = false;
    t.frame = "#c8c8c8";
    t.window = "#d8d8d8";
    t.panel = "#dfdfdf";
    t.editorBg = "#e7e7e7";
    t.editorFg = "#1a1a1a";
    t.gutterBg = "#e7e7e7";
    t.gutterFg = "#767676";
    t.gutterActiveFg = "#1a1a1a";
    t.currentLine = "#dcdcdc";
    t.selection = "#bcbcbc";
    t.border = "#c2c2c2";
    t.accent = "#242424";
    t.textMuted = "#505050";
    t.keyword = "#8a1c88";
    t.type = "#8a5a00";
    t.string = "#2f6f2e";
    t.comment = "#6a6e78";
    t.number = "#7a4e00";
    t.preprocessor = "#b3362b";
    t.function = "#1f55d0";
    t.tag = "#b3362b";
    t.attribute = "#7a4e00";
    t.variable = "#1c1c1c";
    t.property = "#b3362b";
    t.parameter = "#8f5a00";
    t.constant = "#00637f";
    t.termBg = "#eeeeee";
    t.termFg = "#1c1c1c";
    t.gitAdded = "#3a3a3a";
    t.gitModified = "#5a5a5a";
    t.gitDeleted = "#707070";
    t.gitUntracked = "#2a2a2a";
    t.gitRenamed = "#4a4a4a";
    t.gitConflict = "#000000";
    t.gitIgnored = "#808080";
    t.diffAddBg = "#d2d2d2";
    t.diffDelBg = "#e0e0e0";
    t.diffFillBg = "#dcdcdc";
    t.success = "#2e2e2e";
    t.warning = "#585858";
    t.danger = "#000000";
    t.idle = "#7a7a7a";
    t.findMatchBg = "#b0b0b0";
    t.agentBg = "#efebe4";
    t.agentPanel = "#f8f5ef";
    t.agentInput = "#fdfbf7";
    t.agentBorder = "#d8d0c3";
    t.brandGemini = "#2e2e2e";
    t.brandClaude = "#2e2e2e";
    t.brandAndroid = "#2e2e2e";
    static const char *ansi[16] = {"#1a1a1a", "#b3362b", "#2f6f2e", "#8a5a00", "#1f55d0", "#8a1c88", "#00637f", "#5a5a5a", "#4a4a4a", "#c4453a", "#3a803a", "#9a6a00", "#2f65e0", "#9a2c98", "#0a7390", "#ffffff"};
    for (int i = 0; i < 16; ++i)
        t.ansi[i] = QColor(QLatin1String(ansi[i]));
    return t;
}

Theme Theme::darcula_()
{
    // JetBrains Darcula: UI from darcula.theme.json, syntax from the bundled editor scheme, terminal from the
    // published ANSI palette. Git text colours are the scheme's legible greens/blues (its gutter fills are too dark
    // to read as text).
    Theme t;
    t.name = QStringLiteral("Darcula");
    t.dark = true;
    t.frame = "#3c3f41";
    t.window = "#3c3f41";
    t.panel = "#3c3f41";
    t.editorBg = "#2b2b2b";
    t.editorFg = "#a9b7c6";
    t.gutterBg = "#313335";
    t.gutterFg = "#606366";
    t.gutterActiveFg = "#a4a3a3";
    t.currentLine = "#323232";
    t.selection = "#214283";
    t.border = "#515151";
    t.accent = "#4a88c7";
    t.textMuted = "#808080";
    t.keyword = "#cc7832";
    t.type = "#a9b7c6";
    t.string = "#6a8759";
    t.comment = "#808080";
    t.number = "#6897bb";
    t.preprocessor = "#bbb529";
    t.function = "#ffc66d";
    t.tag = "#e8bf6a";
    t.attribute = "#bababa";
    t.variable = "#a9b7c6";
    t.property = "#9876aa";
    t.parameter = "#c3cad6";
    t.constant = "#9876aa";
    t.termBg = "#202020";
    t.termFg = "#adadad";
    t.gitAdded = "#629755";
    t.gitModified = "#6897bb";
    t.gitDeleted = "#bc3f3c";
    t.gitUntracked = "#a5c261";
    t.gitRenamed = "#33c2c1";
    t.gitConflict = "#ff6b68";
    t.gitIgnored = "#808080";
    t.diffAddBg = "#36563a";
    t.diffDelBg = "#623539";
    t.diffFillBg = "#313335";
    t.success = "#008f50";
    t.warning = "#ac7920";
    t.danger = "#e74848";
    t.idle = "#777777";
    t.findMatchBg = "#32593d";
    t.agentBg = "#252628";
    t.agentPanel = "#2f3133";
    t.agentInput = "#2a2b2d";
    t.agentBorder = "#46494b";
    static const char *ansi[16] = {"#000000", "#fa5355", "#126e00", "#c2c300", "#4581eb", "#fa54ff", "#33c2c1", "#adadad",
                                   "#555555", "#fb7172", "#67ff4f", "#ffff00", "#6d9df1", "#fb82ff", "#60d3d1", "#eeeeee"};
    for (int i = 0; i < 16; ++i)
        t.ansi[i] = QColor(QLatin1String(ansi[i]));
    return t;
}

const QList<Theme::Field> &Theme::fields()
{
#define FIELD(member, key, label, group) {key, label, group, [](Theme &t) -> QColor & { return t.member; }}
#define ANSI(i, label) FIELD(ansi[i], "ansi" #i, label, "Terminal colours")
    static const QList<Field> list = {
        FIELD(frame, "frame", "Window frame", "Interface"),
        FIELD(window, "window", "Window background", "Interface"),
        FIELD(panel, "panel", "Panels and menus", "Interface"),
        FIELD(border, "border", "Borders", "Interface"),
        FIELD(accent, "accent", "Accent", "Interface"),
        FIELD(textMuted, "textMuted", "Secondary text", "Interface"),
        FIELD(success, "success", "Success / running", "Interface"),
        FIELD(warning, "warning", "Warning / starting", "Interface"),
        FIELD(danger, "danger", "Error", "Interface"),
        FIELD(idle, "idle", "Idle / stopped", "Interface"),

        FIELD(editorBg, "editorBg", "Background", "Editor"),
        FIELD(editorFg, "editorFg", "Text", "Editor"),
        FIELD(gutterBg, "gutterBg", "Line number background", "Editor"),
        FIELD(gutterFg, "gutterFg", "Line numbers", "Editor"),
        FIELD(gutterActiveFg, "gutterActiveFg", "Current line number", "Editor"),
        FIELD(currentLine, "currentLine", "Current line", "Editor"),
        FIELD(selection, "selection", "Selection", "Editor"),
        FIELD(findMatchBg, "findMatchBg", "Find match", "Editor"),
        FIELD(brandGemini, "brandGemini", "Gemini logo", "AI agent"),
        FIELD(brandClaude, "brandClaude", "Claude logo", "AI agent"),
        FIELD(brandAndroid, "brandAndroid", "Android logo", "Interface"),
        FIELD(agentBg, "agentBg", "Agent background", "AI agent"),
        FIELD(agentPanel, "agentPanel", "Agent header and messages", "AI agent"),
        FIELD(agentInput, "agentInput", "Agent input and diffs", "AI agent"),
        FIELD(agentBorder, "agentBorder", "Agent borders", "AI agent"),

        FIELD(keyword, "keyword", "Keywords", "Syntax"),
        FIELD(type, "type", "Types", "Syntax"),
        FIELD(string, "string", "Strings", "Syntax"),
        FIELD(comment, "comment", "Comments", "Syntax"),
        FIELD(number, "number", "Numbers", "Syntax"),
        FIELD(preprocessor, "preprocessor", "Preprocessor", "Syntax"),
        FIELD(function, "function", "Functions", "Syntax"),
        FIELD(tag, "tag", "Tags", "Syntax"),
        FIELD(attribute, "attribute", "Attributes", "Syntax"),
        FIELD(variable, "variable", "Variables", "Syntax"),
        FIELD(property, "property", "Properties", "Syntax"),
        FIELD(parameter, "parameter", "Parameters", "Syntax"),
        FIELD(constant, "constant", "Constants / enum entries", "Syntax"),

        FIELD(termBg, "termBg", "Background", "Terminal"),
        FIELD(termFg, "termFg", "Text", "Terminal"),
        ANSI(0, "Black"), ANSI(1, "Red"), ANSI(2, "Green"), ANSI(3, "Yellow"),
        ANSI(4, "Blue"), ANSI(5, "Magenta"), ANSI(6, "Cyan"), ANSI(7, "White"),
        ANSI(8, "Bright black"), ANSI(9, "Bright red"), ANSI(10, "Bright green"), ANSI(11, "Bright yellow"),
        ANSI(12, "Bright blue"), ANSI(13, "Bright magenta"), ANSI(14, "Bright cyan"), ANSI(15, "Bright white"),

        FIELD(gitAdded, "gitAdded", "Added", "Git"),
        FIELD(gitModified, "gitModified", "Modified", "Git"),
        FIELD(gitDeleted, "gitDeleted", "Deleted", "Git"),
        FIELD(gitUntracked, "gitUntracked", "Untracked", "Git"),
        FIELD(gitRenamed, "gitRenamed", "Renamed", "Git"),
        FIELD(gitConflict, "gitConflict", "Conflict", "Git"),
        FIELD(gitIgnored, "gitIgnored", "Ignored", "Git"),
        FIELD(diffAddBg, "diffAddBg", "Added lines", "Diff"),
        FIELD(diffDelBg, "diffDelBg", "Removed lines", "Diff"),
        FIELD(diffFillBg, "diffFillBg", "Filler", "Diff"),
    };
#undef ANSI
#undef FIELD
    return list;
}

namespace {
QString colorText(const QColor &c)
{
    return c.name(c.alpha() == 255 ? QColor::HexRgb : QColor::HexArgb);
}
} // namespace

QJsonObject Theme::toJson() const
{
    Theme copy = *this;
    QJsonObject colors;
    for (const Field &f : fields())
        colors.insert(QLatin1String(f.key), colorText(f.ref(copy)));
    QJsonObject o;
    o.insert(QStringLiteral("name"), name);
    o.insert(QStringLiteral("base"), dark ? QStringLiteral("dark") : QStringLiteral("light"));
    o.insert(QStringLiteral("colors"), colors);
    return o;
}

Theme Theme::fromJson(const QJsonObject &obj)
{
    const bool light = obj.value(QStringLiteral("base")).toString() == QLatin1String("light");
    Theme t = light ? light_() : dark_();
    const QString name = obj.value(QStringLiteral("name")).toString().trimmed();
    if (!name.isEmpty())
        t.name = name;
    const QJsonObject colors = obj.value(QStringLiteral("colors")).toObject();
    for (const Field &f : fields()) {
        const QJsonValue v = colors.value(QLatin1String(f.key));
        if (!v.isString())
            continue;
        const QColor c(v.toString().trimmed());
        if (c.isValid())
            f.ref(t) = c;
    }
    return t;
}

Theme Theme::byName(const QString &name)
{
    return ThemeManager::instance().theme(name);
}

Theme Theme::agentView() const
{
    Theme t = *this;
    t.window = agentBg;
    t.panel = agentPanel;
    t.editorBg = agentInput;
    t.border = agentBorder;
    return t;
}

QColor Theme::gitColor(GitKind kind) const
{
    switch (kind) {
    case GitKind::Added: return gitAdded;
    case GitKind::Modified: return gitModified;
    case GitKind::Deleted: return gitDeleted;
    case GitKind::Untracked: return gitUntracked;
    case GitKind::Renamed: return gitRenamed;
    case GitKind::Conflicted: return gitConflict;
    case GitKind::Ignored: return gitIgnored;
    case GitKind::None: break;
    }
    return editorFg;
}

QString Theme::dialogStyleSheet(const QString &chevronFile, const QString &chevronUpFile, const QString &checkFile) const
{
    const QColor strong = dark ? accent.lighter(115) : accent.darker(110);
    const QString hover = QStringLiteral("rgba(%1, %2, %3, 30)").arg(accent.red()).arg(accent.green()).arg(accent.blue());
    // Scoped to dialogs: panels, toolbars and the find bar keep their compact fields.
    return QStringLiteral(R"(
QDialog QLineEdit, QDialog QComboBox, QDialog QSpinBox, QDialog QDoubleSpinBox { background: %6; color: %7; border: 1px solid %2; border-radius: 8px; padding: 5px 10px; selection-background-color: %4; selection-color: %7; }
QDialog QLineEdit:hover, QDialog QComboBox:hover, QDialog QSpinBox:hover, QDialog QDoubleSpinBox:hover { border-color: %5; }
QDialog QLineEdit:focus, QDialog QComboBox:focus, QDialog QComboBox:on, QDialog QSpinBox:focus, QDialog QDoubleSpinBox:focus { border-color: %3; }
QDialog QLineEdit:disabled, QDialog QComboBox:disabled, QDialog QSpinBox:disabled { color: %5; }
QDialog QComboBox { combobox-popup: 0; padding-right: 30px; }
QDialog QComboBox::drop-down { border: 0; width: 30px; subcontrol-origin: padding; subcontrol-position: center right; }
QDialog QComboBox::down-arrow { image: url("%9"); width: 12px; height: 12px; }
QDialog QComboBoxPrivateContainer { background: transparent; border: none; }
QDialog QComboBox QAbstractItemView { background: %1; color: %7; border: 1px solid %2; border-radius: 10px; padding: 5px; outline: 0; }
QDialog QComboBox QAbstractItemView::item { min-height: 28px; padding: 0 10px; border-radius: 6px; }
QDialog QComboBox QAbstractItemView::item:hover { background: %10; color: %7; }
QDialog QComboBox QAbstractItemView::item:selected { background: %3; color: %8; }
QDialog QPushButton { background: %1; color: %7; border: 1px solid %2; border-radius: 8px; padding: 6px 16px; }
QDialog QPushButton:hover { background: %10; border-color: %3; }
QDialog QPushButton:pressed { background: %4; }
QDialog QPushButton:disabled { background: %1; color: %5; border-color: %2; }
QDialog QPushButton:default { background: %3; color: %8; border-color: %3; font-weight: 600; }
QDialog QPushButton:default:hover { background: %11; border-color: %11; }
QDialog QPushButton:default:disabled { background: %1; color: %5; border-color: %2; font-weight: 400; }
QDialog QListView { background: %6; color: %7; border: 1px solid %2; border-radius: 10px; padding: 4px; outline: 0; }
QDialog QListView::item { border-radius: 6px; padding: 4px 6px; }
QDialog QListView::item:hover { background: %10; }
QDialog QListView::item:selected { background: %4; color: %7; }
QDialog QTreeView, QDialog QTableView { background: %6; color: %7; border: 1px solid %2; border-radius: 10px; padding: 4px; outline: 0; show-decoration-selected: 1; gridline-color: %2; }
QDialog QTreeView::item, QDialog QTableView::item { min-height: 24px; padding: 0 6px; border: none; }
QDialog QTreeView::item:hover, QDialog QTableView::item:hover { background: %10; }
QDialog QTreeView::item:selected, QDialog QTableView::item:selected { background: %4; color: %7; }
QDialog QTreeView::branch:hover { background: %10; }
QDialog QTreeView::branch:selected { background: %4; }
QDialog QHeaderView { background: transparent; border: none; }
QDialog QHeaderView::section { background: transparent; color: %5; border: none; border-bottom: 1px solid %2; padding: 5px 8px; font-size: 8pt; font-weight: 600; }
QDialog QHeaderView::section:vertical { border-bottom: none; border-right: 1px solid %2; padding: 0 6px; }
QDialog QTableView QTableCornerButton::section { background: transparent; border: none; border-bottom: 1px solid %2; }
QDialog QCheckBox, QDialog QRadioButton { spacing: 8px; }
QDialogButtonBox { dialogbuttonbox-buttons-have-icons: 0; }
QDialog QSpinBox, QDialog QDoubleSpinBox { padding-right: 26px; }
QDialog QSpinBox::up-button, QDialog QDoubleSpinBox::up-button { subcontrol-origin: border; subcontrol-position: top right; width: 24px; border: none; border-top-right-radius: 8px; }
QDialog QSpinBox::down-button, QDialog QDoubleSpinBox::down-button { subcontrol-origin: border; subcontrol-position: bottom right; width: 24px; border: none; border-bottom-right-radius: 8px; }
QDialog QSpinBox::up-button:hover, QDialog QDoubleSpinBox::up-button:hover, QDialog QSpinBox::down-button:hover, QDialog QDoubleSpinBox::down-button:hover { background: %10; }
QDialog QSpinBox::up-arrow, QDialog QDoubleSpinBox::up-arrow { image: url("%12"); width: 11px; height: 11px; }
QDialog QSpinBox::down-arrow, QDialog QDoubleSpinBox::down-arrow { image: url("%9"); width: 11px; height: 11px; }
QCheckBox::indicator, QRadioButton::indicator { width: 14px; height: 14px; border: 1px solid %5; background: %6; }
QCheckBox::indicator { width: 12px; height: 12px; border-radius: 4px; padding: 1px; }
QRadioButton::indicator { border-radius: 8px; }
QCheckBox::indicator:hover, QRadioButton::indicator:hover { border-color: %3; }
QCheckBox::indicator:checked { background: %3; border-color: %3; image: url("%13"); }
QCheckBox::indicator:checked:hover { background: %11; border-color: %11; }
QCheckBox::indicator:indeterminate { background: qlineargradient(x1:0, y1:0, x2:0, y2:1, stop:0 %6, stop:0.4 %6, stop:0.41 %3, stop:0.59 %3, stop:0.6 %6, stop:1 %6); }
QRadioButton::indicator:checked { border-color: %3; background: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5, stop:0 %3, stop:0.42 %3, stop:0.52 %6, stop:1 %6); }
QCheckBox::indicator:disabled, QRadioButton::indicator:disabled { border-color: %2; background: %1; }
QCheckBox::indicator:checked:disabled { background: %2; border-color: %2; }
QRadioButton::indicator:checked:disabled { background: qradialgradient(cx:0.5, cy:0.5, radius:0.5, fx:0.5, fy:0.5, stop:0 %5, stop:0.42 %5, stop:0.52 %1, stop:1 %1); }
)")
        .arg(panel.name(), border.name(), accent.name(), selection.name(), textMuted.name(), editorBg.name(), editorFg.name(), onAccent().name(),
             chevronFile)
        .arg(hover, strong.name(), chevronUpFile, checkFile);
}

QString Theme::styleSheet() const
{
    const QString fg = editorFg.name();
    return QString(R"(
QMainWindow { background: %15; color: %2; }
QDialog { background: %1; color: %2; }
QWidget { color: %2; }
QMenuBar { background: %15; color: %2; border-bottom: 1px solid %3; }
QMenuBar::item { padding: 4px 9px; background: transparent; }
QMenuBar::item:selected { background: %4; border-radius: 4px; }
QMenu { background: %5; color: %2; border: 1px solid %10; border-radius: 10px; padding: 5px; }
QMenu::item { padding: 6px 26px 6px 12px; margin: 1px 0; border-radius: 6px; background: transparent; }
QMenu::item:selected { background: %6; color: %2; }
QMenu::item:disabled { color: %7; background: transparent; }
QMenu::icon { padding-left: 8px; }
QMenu::right-arrow { width: 8px; height: 8px; margin-right: 8px; }
QMenu::separator { height: 1px; background: %3; margin: 5px 8px; }
QToolBar { background: %15; border: none; spacing: 2px; padding: 2px; }
QToolButton { background: transparent; border: 1px solid transparent; border-radius: 3px; padding: 3px; }
QToolButton:hover { background: %4; }
QToolButton:checked { background: %6; }
QStatusBar { background: %15; color: %7; }
QStatusBar::item { border: none; }
QStatusBar QLabel { padding: 0 8px; color: %7; }
QWidget#island { background: %8; }
QSplitter { background: %15; }
QSplitter::handle { background: transparent; }
QTreeView { background: %5; color: %2; border: none; outline: 0; }
QTreeView::item { padding: 2px 0; }
QTreeView::item:hover { background: %4; }
QTreeView::item:selected { background: %6; color: %2; }
QLabel#panelTitle { background: %5; color: %7; padding: 5px 10px; font-size: 8pt; letter-spacing: 1px; border-bottom: 1px solid %3; }
QLabel#emptyTitle { color: %9; font-size: 22pt; font-weight: bold; }
QLabel#emptyText { color: %7; }
QFrame#welcomeSetup { background: %5; border: 1px solid %3; border-radius: 10px; }
QFrame#welcomeSetup QLabel { background: transparent; }
QTabWidget::pane { border: none; }
QTabBar { background: %1; qproperty-drawBase: 0; }
QTabBar::tab { background: %1; color: %7; padding: 5px 10px; border: none; border-right: 1px solid %3; min-width: 60px; }
QTabBar::tab:selected { background: %8; color: %2; border-top: 2px solid %9; }
QTabBar::tab:hover:!selected { background: %4; }
WaveTabBar { background: %15; }
WaveTabBar::tab, WaveTabBar::tab:selected, WaveTabBar::tab:hover, WaveTabBar::tab:hover:!selected { background: transparent; border: none; padding: 9px 16px; }
WaveTabBar#editorTabs::tab { padding: 9px 10px 9px 16px; }
WaveTabBar::tab:selected, WaveTabBar::tab:hover { color: %2; }
WaveTabBar CloseButton { min-width: 28px; max-width: 28px; min-height: 20px; max-height: 20px; }
WaveTabBar::close-button { margin: 0 8px 0 0; padding: 3px; border-radius: 6px; }
QTabBar#terminalTabs { background: transparent; }
QTabBar#terminalTabs::tab { background: transparent; color: %7; padding: 3px 8px; margin: 4px 2px 4px 0; border: 1px solid transparent; border-radius: 6px; min-width: 0; }
QTabBar#terminalTabs::tab:selected { background: %8; color: %2; border: 1px solid %3; }
QTabBar#terminalTabs::tab:hover:!selected { background: %4; color: %2; }
QTabBar CloseButton { min-width: 20px; max-width: 20px; min-height: 16px; max-height: 16px; }
QTabBar::close-button { image: url(%14); subcontrol-position: right; margin-right: 4px; padding: 2px; border-radius: 3px; }
QTabBar::close-button:hover { background: %6; }
QLineEdit, QSpinBox, QComboBox { background: %8; color: %2; border: 1px solid %3; border-radius: 3px; padding: 3px 5px; selection-background-color: %6; }
QLineEdit:focus { border-color: %9; }
QPushButton { background: %4; color: %2; border: 1px solid %3; border-radius: 3px; padding: 4px 12px; }
QPushButton:hover { border-color: %9; }
QPushButton:default { border-color: %9; }
QPushButton:disabled { color: %7; }
QToolButton::menu-indicator { image: none; width: 0; }
QToolButton { padding: 4px 5px; }
QToolButton#sectionHeader { background: %1; color: %7; border: none; border-radius: 0; border-bottom: 1px solid %3; padding: 5px 8px; text-align: left; font-size: 8pt; font-weight: 600; letter-spacing: 1px; }
QToolButton#sectionHeader:hover { background: %4; color: %2; }
QTabBar#scmTabs { background: %1; }
QTabBar#scmTabs::tab { background: transparent; color: %7; padding: 7px 12px; border: none; border-bottom: 2px solid transparent; min-width: 0; }
QTabBar#scmTabs::tab:selected { background: transparent; color: %2; border-top: none; border-bottom: 2px solid %9; }
QTabBar#scmTabs::tab:hover:!selected { background: %4; }
QPushButton#primaryBtn { background: %9; color: %11; border: 1px solid %9; border-radius: 6px; padding: 6px 12px; font-weight: 600; }
QPushButton#primaryBtn:hover { background: %12; border-color: %12; }
QPushButton#primaryBtn:disabled { background: %4; color: %7; border-color: %3; }
QPushButton#flatBtn { background: transparent; border: none; border-top: 1px solid %3; border-radius: 0; padding: 8px 10px; text-align: left; }
QPushButton#flatBtn:hover { background: %4; }
QFrame#branchPopup, QFrame#palettePopup { background: %5; border: 1px solid %10; border-radius: 8px; }
QFrame#branchPopup QListWidget, QFrame#palettePopup QListWidget { background: transparent; outline: 0; }
QPlainTextEdit { background: %8; border: 1px solid %3; border-radius: 6px; padding: 4px; selection-background-color: %6; }
QPlainTextEdit:focus { border-color: %9; }
QLabel#countPill { background: %13; color: %9; border-radius: 8px; padding: 0 7px; font-weight: 700; font-size: 8pt; }
QToolButton#findBtn { padding: 2px 6px; }
QFrame#findBar { background: %5; border-bottom: 1px solid %3; }
QScrollBar:vertical { background: transparent; width: 12px; margin: 0; }
QScrollBar:horizontal { background: transparent; height: 12px; margin: 0; }
QScrollBar::handle { background: %10; border-radius: 4px; min-height: 24px; min-width: 24px; margin: 2px; }
QScrollBar::handle:hover { background: %7; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: transparent; }
QFrame#explorerNotice { background: %5; border: 1px solid %10; border-radius: 10px; }
QFrame#explorerNotice[error="true"] { border: 1px solid %16; }
QFrame#explorerNotice QLabel { background: transparent; color: %2; }
QToolButton#noticeAction { background: %13; color: %9; border: none; border-radius: 6px; padding: 3px 11px; font-weight: 600; }
QToolButton#noticeAction:hover { background: %9; color: %11; }
QToolButton#noticeSecondary { background: transparent; color: %7; border: none; border-radius: 6px; padding: 3px 8px; }
QToolButton#noticeSecondary:hover { background: %4; color: %2; }
QToolTip { background: %5; color: %2; border: 1px solid %10; border-radius: 8px; padding: 6px 8px; }
QMessageBox, QInputDialog { background: %1; }
)")
        .arg(window.name(),      // 1
             fg,                 // 2
             border.name(),      // 3
             currentLine.name(), // 4
             panel.name(),       // 5
             selection.name(),   // 6
             textMuted.name(),   // 7
             editorBg.name(),    // 8
             accent.name(),      // 9
             gutterFg.name(),    // 10
             onAccent().name(),  // 11
             accent.lighter(dark ? 115 : 108).name(), // 12
             QColor(accent.red(), accent.green(), accent.blue(), dark ? 48 : 36).name(QColor::HexArgb), // 13
             dark ? QStringLiteral(":/new-icons/x-dark.svg") : QStringLiteral(":/new-icons/x-light.svg"), // 14
             frame.name(),       // 15
             danger.name());     // 16
}
