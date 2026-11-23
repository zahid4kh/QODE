#include "android/DrawableImport.h"

#include "android/ResourceDialogStyle.h"
#include "android/ResourcePreview.h"
#include "android/SvgToVector.h"
#include "dialogs/FileDialogs.h"
#include "filesystem/FileManager.h"
#include "platform/Platform.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QBuffer>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QFile>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPushButton>
#include <QRadioButton>
#include <QRegularExpression>
#include <QSpinBox>
#include <QVBoxLayout>

namespace {

const int kPreview = 128;

// A picture on the transparency pattern, for the preview labels.
QPixmap previewPixmap(const QImage &image, qreal dpr)
{
    const int px = qRound(kPreview * dpr);
    QImage canvas(px, px, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter p(&canvas);
    ResourcePreview::checkerboard(&p, canvas.rect(), qRound(8 * dpr));
    if (!image.isNull()) {
        const QImage s = image.scaled(canvas.size(), Qt::KeepAspectRatio, Qt::SmoothTransformation);
        p.drawImage((px - s.width()) / 2, (px - s.height()) / 2, s);
    }
    p.end();
    QPixmap pm = QPixmap::fromImage(canvas);
    pm.setDevicePixelRatio(dpr);
    return pm;
}

QImage svgImage(const QString &svg, int px)
{
    QByteArray bytes = svg.toUtf8();
    QBuffer buf(&bytes);
    buf.open(QIODevice::ReadOnly);
    QImageReader reader(&buf, "svg");
    QSize natural = reader.size();
    if (!natural.isValid() || natural.isEmpty())
        natural = QSize(px, px);
    reader.setScaledSize(natural.scaled(px, px, Qt::KeepAspectRatio));
    return reader.read();
}

QLabel *previewLabel(QWidget *parent)
{
    auto *l = new QLabel(parent);
    l->setFixedSize(kPreview, kPreview);
    l->setAlignment(Qt::AlignCenter);
    return l;
}

QLabel *problemLabel(QWidget *parent)
{
    auto *l = new QLabel(parent);
    l->setWordWrap(true);
    QPalette pal = l->palette();
    pal.setColor(QPalette::WindowText, Theme::byName(SettingsManager::instance().theme()).danger);
    l->setPalette(pal);
    return l;
}

QStringList drawableFolders(const QString &resDir, const QString &first)
{
    QStringList out{first};
    for (const QString &f : QDir(resDir).entryList({QStringLiteral("drawable*")}, QDir::Dirs | QDir::NoDotAndDotDot, QDir::Name))
        if (!out.contains(f))
            out << f;
    if (!out.contains(QStringLiteral("drawable")))
        out << QStringLiteral("drawable");
    return out;
}

} // namespace

QString drawableNameFrom(const QString &fileName)
{
    QString base = QFileInfo(fileName).fileName().section(QLatin1Char('.'), 0, 0).toLower();
    QString out;
    for (const QChar c : base)
        out += (c.isLetterOrNumber() && c.unicode() < 128) ? c : QLatin1Char('_');
    static const QRegularExpression runs(QStringLiteral("_+"));
    out.replace(runs, QStringLiteral("_"));
    while (out.startsWith(QLatin1Char('_')))
        out.remove(0, 1);
    while (out.endsWith(QLatin1Char('_')))
        out.chop(1);
    if (out.isEmpty())
        out = QStringLiteral("image");
    if (out.at(0).isDigit())
        out.prepend(QStringLiteral("ic_"));
    return out;
}

QString drawableNameProblem(const QString &name)
{
    if (name.isEmpty())
        return QObject::tr("Enter a name.");
    static const QRegularExpression re(QStringLiteral("^[a-z_][a-z0-9_]*$"));
    if (!re.match(name).hasMatch())
        return QObject::tr("A drawable's name has lower-case letters, digits and _ and does not start with a digit.");
    return {};
}

// ---- VectorImportDialog ----

VectorImportDialog::VectorImportDialog(const QString &resDir, const QList<AndroidResources::Item> &items, QWidget *parent)
    : QDialog(parent)
    , m_resDir(resDir)
    , m_items(items)
{
    setWindowTitle(tr("Vector Icon from SVG"));
    m_source = new QLineEdit(this);
    m_source->setReadOnly(true);
    auto *browse = new QPushButton(tr("Choose…"), this);
    browse->setAutoDefault(false);
    auto *sourceRow = new QHBoxLayout;
    sourceRow->addWidget(m_source, 1);
    sourceRow->addWidget(browse);
    m_name = new QLineEdit(this);
    m_width = new QDoubleSpinBox(this);
    m_height = new QDoubleSpinBox(this);
    for (QDoubleSpinBox *s : {m_width, m_height}) {
        s->setRange(1, 2048);
        s->setDecimals(1);
        s->setSuffix(QStringLiteral(" dp"));
        s->setValue(24);
    }
    auto *sizeRow = new QHBoxLayout;
    sizeRow->addWidget(m_width);
    sizeRow->addWidget(new QLabel(QStringLiteral("×"), this));
    sizeRow->addWidget(m_height);
    sizeRow->addStretch();
    m_folder = new QComboBox(this);
    m_folder->setEditable(true);
    m_folder->addItems(drawableFolders(resDir, QStringLiteral("drawable")));
    auto *form = new QFormLayout;
    form->addRow(tr("SVG file:"), sourceRow);
    form->addRow(tr("Name:"), m_name);
    form->addRow(tr("Size:"), sizeRow);
    form->addRow(tr("Folder:"), m_folder);

    m_original = previewLabel(this);
    m_converted = previewLabel(this);
    auto *previews = new QHBoxLayout;
    auto column = [this](QLabel *pic, const QString &caption) {
        auto *v = new QVBoxLayout;
        v->addWidget(pic, 0, Qt::AlignHCenter);
        auto *c = new QLabel(caption, this);
        c->setAlignment(Qt::AlignCenter);
        c->setObjectName(QStringLiteral("mutedLabel"));
        v->addWidget(c);
        return v;
    };
    previews->addStretch();
    previews->addLayout(column(m_original, tr("SVG")));
    previews->addSpacing(24);
    previews->addLayout(column(m_converted, tr("VectorDrawable")));
    previews->addStretch();
    m_warnings = new QLabel(this);
    m_warnings->setWordWrap(true);
    m_warnings->setObjectName(QStringLiteral("mutedLabel"));
    m_problem = problemLabel(this);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Add"));
    auto *lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addLayout(previews);
    lay->addWidget(m_warnings);
    lay->addWidget(m_problem);
    lay->addWidget(buttons);

    connect(browse, &QPushButton::clicked, this, &VectorImportDialog::browse);
    connect(buttons, &QDialogButtonBox::accepted, this, &VectorImportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_name, &QLineEdit::textChanged, this, &VectorImportDialog::validate);
    connect(m_folder, &QComboBox::currentTextChanged, this, &VectorImportDialog::validate);
    connect(m_width, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double w) {
        const QSignalBlocker b(m_height);
        m_height->setValue(w / m_aspect);
        convert();
    });
    connect(m_height, qOverload<double>(&QDoubleSpinBox::valueChanged), this, [this](double h) {
        const QSignalBlocker b(m_width);
        m_width->setValue(h * m_aspect);
        convert();
    });
    validate();
    ResourceDialogStyle::apply(this);
    resize(qMax(480, sizeHint().width()), sizeHint().height());
}

void VectorImportDialog::browse()
{
    const QString file = FileDialogs::getOpenFileName(this, tr("Choose an SVG File"), m_source->text().isEmpty() ? QDir::homePath() : QFileInfo(QDir::fromNativeSeparators(m_source->text())).absolutePath(), tr("SVG files (*.svg)"));
    if (!file.isEmpty())
        setSource(file);
}

void VectorImportDialog::setSource(const QString &svgFile)
{
    m_source->setText(QDir::toNativeSeparators(svgFile));
    m_svg.clear();
    QString text;
    if (FileManager::readText(svgFile, &text))
        m_svg = text;
    if (m_name->text().isEmpty() || m_name->property("auto").toBool()) {
        m_name->setText(drawableNameFrom(svgFile));
        m_name->setProperty("auto", true);
    }
    const QSizeF natural = SvgToVector::naturalSize(m_svg);
    m_aspect = natural.isValid() && natural.height() > 0 ? natural.width() / natural.height() : 1;
    {
        const QSignalBlocker a(m_width), b(m_height);
        // Icons stay 24dp wide; a tall or wide drawing keeps its proportions.
        m_width->setValue(m_aspect >= 1 ? 24 : 24 * m_aspect);
        m_height->setValue(m_aspect >= 1 ? 24 / m_aspect : 24);
    }
    const qreal dpr = devicePixelRatioF();
    m_original->setPixmap(previewPixmap(m_svg.isEmpty() ? QImage() : svgImage(m_svg, qRound(kPreview * dpr)), dpr));
    convert();
    resize(qMax(width(), sizeHint().width()), qMax(height(), sizeHint().height())); // the file list / warnings arrived
}

void VectorImportDialog::convert()
{
    m_xml.clear();
    QString error;
    QStringList warnings;
    if (!m_svg.isEmpty())
        m_xml = SvgToVector::convert(m_svg, m_width->value(), m_height->value(), &warnings, &error);
    const qreal dpr = devicePixelRatioF();
    QImage drawn;
    if (!m_xml.isEmpty()) {
        const QString back = AndroidResources::vectorToSvg(m_xml, [this](const QString &v) { return AndroidResources::resolveColor(m_items, v); });
        drawn = svgImage(back, qRound(kPreview * dpr));
    }
    m_converted->setPixmap(previewPixmap(drawn, dpr));
    m_warnings->setText(warnings.isEmpty() ? QString() : tr("Left out or changed:") + QStringLiteral("\n• ") + warnings.join(QStringLiteral("\n• ")));
    if (!error.isEmpty())
        m_xml.clear();
    m_problem->setProperty("convertError", error);
    validate();
}

QString VectorImportDialog::name() const { return m_name->text().trimmed(); }

QString VectorImportDialog::file() const
{
    return m_resDir + QLatin1Char('/') + m_folder->currentText().trimmed() + QLatin1Char('/') + name() + QStringLiteral(".xml");
}

void VectorImportDialog::validate()
{
    QString problem = m_problem->property("convertError").toString();
    if (problem.isEmpty() && m_svg.isEmpty())
        problem = m_source->text().isEmpty() ? tr("Choose an SVG file.") : tr("The file cannot be read.");
    if (problem.isEmpty())
        problem = drawableNameProblem(name());
    static const QRegularExpression folderRe(QStringLiteral("^drawable(-[A-Za-z0-9+_]+)*$"));
    if (problem.isEmpty() && !folderRe.match(m_folder->currentText().trimmed()).hasMatch())
        problem = tr("The folder must be drawable or drawable-<qualifiers>.");
    QString note;
    if (problem.isEmpty()) {
        for (const AndroidResources::Item &i : AndroidResources::find(m_items, QStringLiteral("drawable"), name()))
            if (QFileInfo(i.file).absolutePath() == QFileInfo(file()).absolutePath() && !Platform::samePath(i.file, file()))
                problem = tr("%1 already has a drawable named %2 (%3).").arg(m_folder->currentText(), name(), QFileInfo(i.file).fileName());
        if (problem.isEmpty() && QFileInfo::exists(file()))
            note = tr("%1 exists and will be replaced.").arg(QFileInfo(file()).fileName());
    }
    m_problem->setText(problem.isEmpty() ? note : problem);
    m_ok->setEnabled(problem.isEmpty() && !m_xml.isEmpty());
}

void VectorImportDialog::accept()
{
    m_name->setProperty("auto", false);
    validate();
    if (m_ok->isEnabled())
        QDialog::accept();
}

// ---- PictureImportDialog ----

PictureImportDialog::PictureImportDialog(const QString &resDir, const QList<AndroidResources::Item> &items, QWidget *parent)
    : QDialog(parent)
    , m_resDir(resDir)
    , m_items(items)
{
    setWindowTitle(tr("Add a Picture"));
    m_source = new QLineEdit(this);
    m_source->setReadOnly(true);
    auto *browse = new QPushButton(tr("Choose…"), this);
    browse->setAutoDefault(false);
    auto *sourceRow = new QHBoxLayout;
    sourceRow->addWidget(m_source, 1);
    sourceRow->addWidget(browse);
    m_name = new QLineEdit(this);
    m_asIs = new QRadioButton(tr("As it is, in the folder:"), this);
    m_folder = new QComboBox(this);
    m_folder->setEditable(true);
    m_folder->addItems(drawableFolders(resDir, QStringLiteral("drawable-nodpi")));
    m_folder->setToolTip(tr("drawable-nodpi: never scaled by the system; drawable: treated as mdpi and scaled up on denser screens"));
    auto *asIsRow = new QHBoxLayout;
    asIsRow->addWidget(m_asIs);
    asIsRow->addWidget(m_folder, 1);
    m_scaled = new QRadioButton(tr("Scaled for each screen density, at a width of:"), this);
    m_dp = new QSpinBox(this);
    m_dp->setRange(1, 2000);
    m_dp->setSuffix(QStringLiteral(" dp"));
    m_dp->setValue(48);
    auto *scaledRow = new QHBoxLayout;
    scaledRow->addWidget(m_scaled);
    scaledRow->addWidget(m_dp);
    scaledRow->addStretch();
    m_asIs->setChecked(true);
    auto *form = new QFormLayout;
    form->addRow(tr("Picture:"), sourceRow);
    form->addRow(tr("Name:"), m_name);
    form->addRow(QString(), asIsRow);
    form->addRow(QString(), scaledRow);
    m_preview = previewLabel(this);
    m_info = new QLabel(this);
    m_info->setWordWrap(true);
    m_info->setObjectName(QStringLiteral("mutedLabel"));
    auto *previewRow = new QHBoxLayout;
    previewRow->addWidget(m_preview);
    previewRow->addWidget(m_info, 1);
    m_problem = problemLabel(this);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Add"));
    auto *lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addLayout(previewRow);
    lay->addWidget(m_problem);
    lay->addWidget(buttons);

    connect(browse, &QPushButton::clicked, this, &PictureImportDialog::browse);
    connect(buttons, &QDialogButtonBox::accepted, this, &PictureImportDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    for (QRadioButton *b : {m_asIs, m_scaled})
        connect(b, &QRadioButton::toggled, this, &PictureImportDialog::validate);
    connect(m_name, &QLineEdit::textChanged, this, &PictureImportDialog::validate);
    connect(m_folder, &QComboBox::currentTextChanged, this, &PictureImportDialog::validate);
    connect(m_dp, qOverload<int>(&QSpinBox::valueChanged), this, &PictureImportDialog::validate);
    validate();
    ResourceDialogStyle::apply(this);
    resize(qMax(480, sizeHint().width()), sizeHint().height());
}

void PictureImportDialog::browse()
{
    const QString file = FileDialogs::getOpenFileName(this, tr("Choose a Picture"), m_source->text().isEmpty() ? QDir::homePath() : QFileInfo(QDir::fromNativeSeparators(m_source->text())).absolutePath(), tr("Pictures (*.png *.jpg *.jpeg *.webp *.gif *.bmp)"));
    if (!file.isEmpty())
        setSource(file);
}

void PictureImportDialog::setSource(const QString &file)
{
    m_source->setText(QDir::toNativeSeparators(file));
    if (m_name->text().isEmpty() || m_name->property("auto").toBool()) {
        m_name->setText(drawableNameFrom(file));
        m_name->setProperty("auto", true);
    }
    load();
    resize(qMax(width(), sizeHint().width()), qMax(height(), sizeHint().height())); // the file list / warnings arrived
}

void PictureImportDialog::load()
{
    QImageReader reader(QDir::fromNativeSeparators(m_source->text()));
    reader.setAutoTransform(true);
    m_image = reader.read();
    const qreal dpr = devicePixelRatioF();
    m_preview->setPixmap(previewPixmap(m_image, dpr));
    if (!m_image.isNull()) // a sensible dp width: the picture as xxxhdpi, at most 360dp
        m_dp->setValue(qBound(1, m_image.width() / 4, 360));
    validate();
}

QString PictureImportDialog::name() const { return m_name->text().trimmed(); }

QList<QPair<QString, QByteArray>> PictureImportDialog::outputs() const
{
    QList<QPair<QString, QByteArray>> out;
    if (m_image.isNull())
        return out;
    const QString source = QDir::fromNativeSeparators(m_source->text());
    if (m_asIs->isChecked()) {
        QString ext = QFileInfo(source).suffix().toLower();
        if (ext == QLatin1String("jpeg"))
            ext = QStringLiteral("jpg");
        QByteArray bytes;
        QFile f(source);
        if (ext == QLatin1String("png") || ext == QLatin1String("jpg") || ext == QLatin1String("webp")) {
            if (f.open(QIODevice::ReadOnly))
                bytes = f.readAll();
        } else { // gif / bmp: aapt takes them, but PNG is what Android projects use
            ext = QStringLiteral("png");
            QBuffer buf(&bytes);
            buf.open(QIODevice::WriteOnly);
            m_image.save(&buf, "PNG");
        }
        out << qMakePair(m_resDir + QLatin1Char('/') + m_folder->currentText().trimmed() + QLatin1Char('/') + name() + QLatin1Char('.') + ext, bytes);
        return out;
    }
    static const QList<QPair<const char *, double>> densities{{"mdpi", 1}, {"hdpi", 1.5}, {"xhdpi", 2}, {"xxhdpi", 3}, {"xxxhdpi", 4}};
    for (const auto &d : densities) {
        const int w = qMax(1, qRound(m_dp->value() * d.second));
        const QImage img = m_image.scaledToWidth(w, Qt::SmoothTransformation);
        QByteArray bytes;
        QBuffer buf(&bytes);
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
        out << qMakePair(m_resDir + QStringLiteral("/drawable-") + QLatin1String(d.first) + QLatin1Char('/') + name() + QStringLiteral(".png"), bytes);
    }
    return out;
}

void PictureImportDialog::validate()
{
    m_folder->setEnabled(m_asIs->isChecked());
    m_dp->setEnabled(m_scaled->isChecked());
    QString problem;
    if (m_image.isNull())
        problem = m_source->text().isEmpty() ? tr("Choose a picture.") : tr("The picture cannot be read.");
    if (problem.isEmpty())
        problem = drawableNameProblem(name());
    static const QRegularExpression folderRe(QStringLiteral("^drawable(-[A-Za-z0-9+_]+)*$"));
    if (problem.isEmpty() && m_asIs->isChecked() && !folderRe.match(m_folder->currentText().trimmed()).hasMatch())
        problem = tr("The folder must be drawable or drawable-<qualifiers>.");
    QStringList replaced;
    QString info;
    if (!m_image.isNull()) {
        info = tr("%1 × %2 px").arg(m_image.width()).arg(m_image.height());
        if (m_scaled->isChecked()) {
            const int w4 = m_dp->value() * 4;
            info += QStringLiteral("\n") + tr("Written as PNG to drawable-mdpi … drawable-xxxhdpi (%1 to %2 px wide).").arg(m_dp->value()).arg(w4);
            if (w4 > m_image.width())
                info += QStringLiteral("\n") + tr("The densest copies are scaled up from a smaller picture: they may look soft.");
        }
    }
    if (problem.isEmpty())
        for (const auto &o : outputs()) {
            if (QFileInfo::exists(o.first))
                replaced << QDir(m_resDir).relativeFilePath(o.first);
            // name.xml next to a new name.png: two drawables with one name, which aapt refuses
            for (const AndroidResources::Item &i : AndroidResources::find(m_items, QStringLiteral("drawable"), name()))
                if (problem.isEmpty() && QFileInfo(i.file).absolutePath() == QFileInfo(o.first).absolutePath() && !Platform::samePath(i.file, o.first))
                    problem = tr("%1 already has a drawable named %2 (%3).").arg(QFileInfo(o.first).absoluteDir().dirName(), name(), QFileInfo(i.file).fileName());
        }
    m_info->setText(info);
    m_problem->setText(problem.isEmpty() && !replaced.isEmpty() ? tr("Will be replaced: %1").arg(replaced.join(QStringLiteral(", "))) : problem);
    m_ok->setEnabled(problem.isEmpty());
}

void PictureImportDialog::accept()
{
    validate();
    if (m_ok->isEnabled())
        QDialog::accept();
}
