#include "android/NewResourceDialog.h"

#include "android/ResourceDialogStyle.h"
#include "android/ResourcePreview.h"
#include "android/ResourceXml.h"
#include "filesystem/FileManager.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QCheckBox>
#include <QColorDialog>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

QString typeTitle(const QString &type)
{
    if (type == QLatin1String("string"))
        return QObject::tr("New String Resource");
    if (type == QLatin1String("color"))
        return QObject::tr("New Color Resource");
    if (type == QLatin1String("dimen"))
        return QObject::tr("New Dimension Resource");
    if (type == QLatin1String("bool"))
        return QObject::tr("New Boolean Resource");
    return QObject::tr("New Integer Resource");
}

} // namespace

QString NewResourceDialog::defaultFile(const QString &type)
{
    if (type == QLatin1String("string") || type == QLatin1String("plurals"))
        return QStringLiteral("strings.xml");
    if (type == QLatin1String("color"))
        return QStringLiteral("colors.xml");
    if (type == QLatin1String("dimen"))
        return QStringLiteral("dimens.xml");
    if (type == QLatin1String("bool"))
        return QStringLiteral("bools.xml");
    if (type == QLatin1String("integer"))
        return QStringLiteral("integers.xml");
    return QStringLiteral("values.xml");
}

QString NewResourceDialog::nameProblem(const QString &name)
{
    if (name.isEmpty())
        return tr("Enter a name.");
    static const QRegularExpression re(QStringLiteral("^[A-Za-z_][A-Za-z0-9_.]*$"));
    if (!re.match(name).hasMatch())
        return tr("A name has letters, digits, _ and . and does not start with a digit.");
    static const QStringList keywords{QStringLiteral("class"), QStringLiteral("package"), QStringLiteral("import"), QStringLiteral("new"),
                                      QStringLiteral("public"), QStringLiteral("return"), QStringLiteral("true"), QStringLiteral("false"),
                                      QStringLiteral("null"), QStringLiteral("int"), QStringLiteral("default"), QStringLiteral("static")};
    if (keywords.contains(name))
        return tr("\"%1\" is a Java keyword: R.%1 would not compile.").arg(name);
    return {};
}

QString NewResourceDialog::valueProblem(const QString &type, const QString &value)
{
    const QString v = value.trimmed();
    const bool reference = v.startsWith(QLatin1Char('@')) || v.startsWith(QLatin1Char('?'));
    if (type == QLatin1String("color")) {
        if (reference || AndroidResources::parseHex(v).isValid())
            return {};
        return tr("A colour is #RGB, #ARGB, #RRGGBB or #AARRGGBB, or a reference such as @color/x.");
    }
    if (type == QLatin1String("dimen")) {
        static const QRegularExpression re(QStringLiteral("^-?\\d+(\\.\\d+)?(dp|dip|sp|px|pt|in|mm)$"));
        if (reference || re.match(v).hasMatch())
            return {};
        return tr("A dimension is a number with a unit: 16dp, 14sp, 1px, 2pt, 1in, 5mm.");
    }
    if (type == QLatin1String("bool")) {
        if (reference || v == QLatin1String("true") || v == QLatin1String("false"))
            return {};
        return tr("A boolean is true or false.");
    }
    if (type == QLatin1String("integer")) {
        bool ok = false;
        v.toLongLong(&ok, 0);
        if (reference || ok)
            return {};
        return tr("An integer is a whole number.");
    }
    return {};
}

NewResourceDialog::NewResourceDialog(const QString &type, const QString &resDir, const QList<AndroidResources::Item> &items, QWidget *parent)
    : QDialog(parent)
    , m_type(type)
    , m_resDir(resDir)
    , m_items(items)
{
    setWindowTitle(typeTitle(type));
    auto *form = new QFormLayout;
    m_name = new QLineEdit(this);
    m_name->setPlaceholderText(type == QLatin1String("string") ? QStringLiteral("welcome_message") : QStringLiteral("name"));
    form->addRow(tr("Name:"), m_name);
    if (type == QLatin1String("string")) {
        m_text = new QPlainTextEdit(this);
        m_text->setTabChangesFocus(true);
        m_text->setFixedHeight(m_text->fontMetrics().lineSpacing() * 3 + 12);
        m_text->setPlaceholderText(tr("The text as it should appear (quotes and apostrophes are escaped for you)"));
        form->addRow(tr("Value:"), m_text);
        connect(m_text, &QPlainTextEdit::textChanged, this, &NewResourceDialog::validate);
    } else {
        m_value = new QLineEdit(this);
        static const QHash<QString, QString> hints{{QStringLiteral("color"), QStringLiteral("#FF6750A4")},
                                                   {QStringLiteral("dimen"), QStringLiteral("16dp")},
                                                   {QStringLiteral("bool"), QStringLiteral("true")},
                                                   {QStringLiteral("integer"), QStringLiteral("0")}};
        m_value->setPlaceholderText(hints.value(type));
        connect(m_value, &QLineEdit::textChanged, this, &NewResourceDialog::validate);
        if (type == QLatin1String("color")) {
            auto *row = new QHBoxLayout;
            row->setContentsMargins(0, 0, 0, 0);
            m_swatch = new QToolButton(this);
            m_swatch->setToolTip(tr("Pick a Color"));
            m_swatch->setCursor(Qt::PointingHandCursor);
            m_swatch->setIconSize(QSize(18, 18));
            row->addWidget(m_value, 1);
            row->addWidget(m_swatch);
            form->addRow(tr("Value:"), row);
            connect(m_swatch, &QToolButton::clicked, this, [this] {
                QColor initial = AndroidResources::parseHex(m_value->text().trimmed());
                const QColor c = QColorDialog::getColor(initial.isValid() ? initial : QColor(0x67, 0x50, 0xa4), this, tr("Pick a Color"),
                                                        QColorDialog::ShowAlphaChannel);
                if (c.isValid())
                    m_value->setText(AndroidResources::colorText(m_value->text().trimmed().isEmpty() ? QStringLiteral("#FFFFFFFF") : m_value->text().trimmed(), c));
            });
        } else {
            form->addRow(tr("Value:"), m_value);
        }
    }
    m_folder = new QComboBox(this);
    m_folder->setEditable(true);
    QStringList folders{QStringLiteral("values")};
    for (const QString &f : QDir(resDir).entryList({QStringLiteral("values-*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        folders << f;
    m_folder->addItems(folders);
    m_folder->setToolTip(tr("values-de: German, values-night: dark theme, values-v31: Android 12 and newer …"));
    form->addRow(tr("Folder:"), m_folder);
    m_file = new QComboBox(this);
    m_file->setEditable(true);
    form->addRow(tr("File:"), m_file);
    if (type == QLatin1String("string")) {
        m_translatable = new QCheckBox(tr("Translatable"), this);
        m_translatable->setChecked(true);
        m_translatable->setToolTip(tr("Off: translatable=\"false\" (names, keys and other text that stays the same in every language)"));
        form->addRow(QString(), m_translatable);
    }
    m_problem = new QLabel(this);
    m_problem->setWordWrap(true);
    QPalette pal = m_problem->palette();
    pal.setColor(QPalette::WindowText, Theme::byName(SettingsManager::instance().theme()).danger);
    m_problem->setPalette(pal);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Add"));
    connect(buttons, &QDialogButtonBox::accepted, this, &NewResourceDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    auto *lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addWidget(m_problem);
    lay->addWidget(buttons);

    connect(m_name, &QLineEdit::textChanged, this, &NewResourceDialog::validate);
    connect(m_folder, &QComboBox::currentTextChanged, this, [this] {
        fillFiles();
        validate();
    });
    connect(m_file, &QComboBox::currentTextChanged, this, &NewResourceDialog::validate);
    fillFiles();
    validate();
    ResourceDialogStyle::apply(this);
    resize(qMax(420, sizeHint().width()), sizeHint().height());
}

void NewResourceDialog::setName(const QString &name) { m_name->setText(name); }

void NewResourceDialog::setValue(const QString &value)
{
    if (m_text)
        m_text->setPlainText(value);
    else
        m_value->setText(value);
}

QString NewResourceDialog::name() const { return m_name->text().trimmed(); }

QString NewResourceDialog::file() const
{
    return m_resDir + QLatin1Char('/') + m_folder->currentText().trimmed() + QLatin1Char('/') + m_file->currentText().trimmed();
}

QString NewResourceDialog::valueText() const { return m_text ? m_text->toPlainText() : m_value->text().trimmed(); }

QString NewResourceDialog::element() const
{
    const QString inner = m_text ? ResourceXml::escape(valueText()) : ResourceXml::attrEscape(valueText()).replace(QStringLiteral("&quot;"), QStringLiteral("\""));
    const QString extra = m_translatable && !m_translatable->isChecked() ? QStringLiteral("translatable=\"false\"") : QString();
    return ResourceXml::element(ResourceXml::tagOf(m_type), name(), inner, extra);
}

void NewResourceDialog::fillFiles()
{
    const QString folder = m_resDir + QLatin1Char('/') + m_folder->currentText().trimmed();
    const QString keep = m_file->currentText();
    QStringList files = QDir(folder).entryList({QStringLiteral("*.xml")}, QDir::Files, QDir::Name);
    // The file the type usually lives in, else one that already holds this type, else the usual name.
    QString pick = defaultFile(m_type);
    if (!files.contains(pick))
        for (const AndroidResources::Item &i : std::as_const(m_items))
            if (i.type == m_type && QFileInfo(i.file).absolutePath() == QDir(folder).absolutePath()) {
                pick = QFileInfo(i.file).fileName();
                break;
            }
    if (!files.contains(pick))
        files.prepend(pick);
    const QSignalBlocker block(m_file);
    m_file->clear();
    m_file->addItems(files);
    m_file->setCurrentText(keep.isEmpty() || !files.contains(keep) ? pick : keep);
}

void NewResourceDialog::validate()
{
    QString problem = nameProblem(name());
    if (problem.isEmpty()) {
        const QString folder = QDir(m_resDir + QLatin1Char('/') + m_folder->currentText().trimmed()).absolutePath();
        for (const AndroidResources::Item &i : std::as_const(m_items))
            if (i.type == m_type && AndroidResources::field(i.name) == AndroidResources::field(name()) &&
                QFileInfo(i.file).absolutePath() == folder) {
                problem = tr("%1 already has %2 (%3).").arg(m_folder->currentText(), name(), QFileInfo(i.file).fileName());
                break;
            }
    }
    if (problem.isEmpty() && !m_text && !valueText().isEmpty())
        problem = valueProblem(m_type, valueText());
    if (problem.isEmpty() && !m_text && valueText().isEmpty())
        problem = tr("Enter a value.");
    static const QRegularExpression folderRe(QStringLiteral("^values(-[A-Za-z0-9+_]+)*$"));
    if (problem.isEmpty() && !folderRe.match(m_folder->currentText().trimmed()).hasMatch())
        problem = tr("The folder must be values or values-<qualifiers>.");
    if (problem.isEmpty() && !m_file->currentText().trimmed().endsWith(QLatin1String(".xml")))
        problem = tr("The file must be an .xml file.");
    if (problem.isEmpty() && QFileInfo::exists(file())) {
        // An existing file must be a values file QODE can add to.
        QString text;
        if (FileManager::readText(file(), &text) && !ResourceXml::parse(text).valid)
            problem = tr("%1 has no <resources> element.").arg(m_file->currentText());
    }
    if (m_swatch) {
        const QColor c = AndroidResources::parseHex(valueText());
        const qreal dpr = devicePixelRatioF();
        QImage img = ResourcePreview::swatch(c.isValid() ? c : QColor(Qt::transparent), QSize(qRound(18 * dpr), qRound(18 * dpr)));
        img.setDevicePixelRatio(dpr);
        m_swatch->setIcon(QIcon(QPixmap::fromImage(img)));
    }
    m_problem->setText(name().isEmpty() ? QString() : problem);
    m_ok->setEnabled(problem.isEmpty());
}

void NewResourceDialog::accept()
{
    validate();
    if (m_ok->isEnabled())
        QDialog::accept();
}
