#include "android/LauncherIconDialog.h"

#include "android/ResourceDialogStyle.h"
#include "android/ResourcePreview.h"
#include "dialogs/FileDialogs.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QBuffer>
#include <QCheckBox>
#include <QColorDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSlider>
#include <QToolButton>
#include <QVBoxLayout>

namespace {

const QList<QPair<QString, double>> &densities()
{
    static const QList<QPair<QString, double>> d{{QStringLiteral("mdpi"), 1}, {QStringLiteral("hdpi"), 1.5}, {QStringLiteral("xhdpi"), 2},
                                                 {QStringLiteral("xxhdpi"), 3}, {QStringLiteral("xxxhdpi"), 4}};
    return d;
}

QByteArray png(const QImage &img)
{
    QByteArray bytes;
    QBuffer buf(&bytes);
    buf.open(QIODevice::WriteOnly);
    img.save(&buf, "PNG");
    return bytes;
}

// `image` scaled to fit a `box`-pixel square, centred on a `canvas`-pixel transparent square.
QImage centred(const QImage &image, int canvas, int box)
{
    QImage out(canvas, canvas, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    if (image.isNull())
        return out;
    const QImage s = image.scaled(box, box, Qt::KeepAspectRatio, Qt::SmoothTransformation);
    QPainter p(&out);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawImage((canvas - s.width()) / 2, (canvas - s.height()) / 2, s);
    return out;
}

const int kPreview = 72;

} // namespace

LauncherIconDialog::LauncherIconDialog(const QString &resDir, const QString &name, QWidget *parent)
    : QDialog(parent)
    , m_resDir(resDir)
    , m_name(name.isEmpty() ? QStringLiteral("ic_launcher") : name)
{
    setWindowTitle(tr("Launcher Icon"));
    m_source = new QLineEdit(this);
    m_source->setReadOnly(true);
    auto *browse = new QPushButton(tr("Choose…"), this);
    browse->setAutoDefault(false);
    auto *sourceRow = new QHBoxLayout;
    sourceRow->addWidget(m_source, 1);
    sourceRow->addWidget(browse);
    m_color = new QToolButton(this);
    m_color->setCursor(Qt::PointingHandCursor);
    m_color->setIconSize(QSize(20, 20));
    m_color->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    m_scale = new QSlider(Qt::Horizontal, this);
    m_scale->setRange(40, 100);
    m_scale->setValue(80);
    m_scale->setToolTip(tr("How much of the visible area the picture fills"));
    m_adaptive = new QCheckBox(tr("Adaptive icon (Android 8 and newer: the launcher picks the shape)"), this);
    m_adaptive->setChecked(true);
    m_round = new QCheckBox(tr("Round icon (%1_round)").arg(m_name), this);
    m_round->setChecked(true);
    m_monochrome = new QCheckBox(tr("Themed icon (Android 13): the picture's outline in the user's colours"), this);
    auto *form = new QFormLayout;
    form->addRow(tr("Picture:"), sourceRow);
    form->addRow(tr("Background:"), m_color);
    form->addRow(tr("Size:"), m_scale);
    form->addRow(QString(), m_adaptive);
    form->addRow(QString(), m_round);
    form->addRow(QString(), m_monochrome);

    auto *previews = new QHBoxLayout;
    previews->addStretch();
    for (const QString &caption : {tr("Circle"), tr("Squircle"), tr("Rounded"), tr("Legacy"), tr("Round")}) {
        auto *col = new QVBoxLayout;
        auto *pic = new QLabel(this);
        pic->setFixedSize(kPreview, kPreview);
        pic->setAlignment(Qt::AlignCenter);
        auto *c = new QLabel(caption, this);
        c->setAlignment(Qt::AlignCenter);
        c->setObjectName(QStringLiteral("mutedLabel"));
        col->addWidget(pic, 0, Qt::AlignHCenter);
        col->addWidget(c);
        previews->addLayout(col);
        previews->addSpacing(8);
        m_previews << pic;
    }
    previews->addStretch();
    m_files = new QLabel(this);
    m_files->setWordWrap(true);
    m_files->setObjectName(QStringLiteral("mutedLabel"));
    m_files->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_problem = new QLabel(this);
    m_problem->setWordWrap(true);
    QPalette pal = m_problem->palette();
    pal.setColor(QPalette::WindowText, Theme::byName(SettingsManager::instance().theme()).warning);
    m_problem->setPalette(pal);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    m_ok = buttons->button(QDialogButtonBox::Ok);
    m_ok->setText(tr("Write Icons"));
    auto *lay = new QVBoxLayout(this);
    lay->addLayout(form);
    lay->addLayout(previews);
    lay->addWidget(m_files);
    lay->addWidget(m_problem);
    lay->addWidget(buttons);

    connect(browse, &QPushButton::clicked, this, &LauncherIconDialog::browse);
    connect(buttons, &QDialogButtonBox::accepted, this, &LauncherIconDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(m_color, &QToolButton::clicked, this, [this] {
        const QColor c = QColorDialog::getColor(m_background, this, tr("Background Color"));
        if (c.isValid()) {
            m_background = c;
            refresh();
        }
    });
    connect(m_scale, &QSlider::valueChanged, this, &LauncherIconDialog::refresh);
    for (QCheckBox *b : {m_adaptive, m_round, m_monochrome})
        connect(b, &QCheckBox::toggled, this, &LauncherIconDialog::refresh);
    refresh();
    ResourceDialogStyle::apply(this);
    resize(qMax(560, sizeHint().width()), sizeHint().height());
}

void LauncherIconDialog::browse()
{
    const QString file = FileDialogs::getOpenFileName(this, tr("Choose a Picture"), m_source->text().isEmpty() ? QDir::homePath() : QFileInfo(QDir::fromNativeSeparators(m_source->text())).absolutePath(), tr("Pictures (*.png *.jpg *.jpeg *.webp *.svg)"));
    if (!file.isEmpty())
        setSource(file);
}

void LauncherIconDialog::setSource(const QString &file)
{
    m_source->setText(QDir::toNativeSeparators(file));
    QImageReader reader(file);
    reader.setAutoTransform(true);
    if (file.endsWith(QLatin1String(".svg"), Qt::CaseInsensitive)) {
        QSize natural = reader.size();
        if (!natural.isValid() || natural.isEmpty())
            natural = QSize(1024, 1024);
        reader.setScaledSize(natural.scaled(1024, 1024, Qt::KeepAspectRatio));
    }
    m_image = reader.read().convertToFormat(QImage::Format_ARGB32_Premultiplied);
    refresh();
    resize(qMax(width(), sizeHint().width()), qMax(height(), sizeHint().height())); // the file list / warnings arrived
}

// The legacy icon: the picture on a rounded square of the background colour (a circle for the round one).
QImage LauncherIconDialog::legacy(int px, bool round) const
{
    QImage out(px, px, QImage::Format_ARGB32_Premultiplied);
    out.fill(Qt::transparent);
    QPainter p(&out);
    p.setRenderHint(QPainter::Antialiasing);
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    const qreal margin = px * (round ? 2.0 : 3.0) / 48.0; // Material keyline: 44dp square, 44dp circle in 48dp
    const QRectF shape(margin, margin, px - 2 * margin, px - 2 * margin);
    QPainterPath path;
    if (round)
        path.addEllipse(shape);
    else
        path.addRoundedRect(shape, shape.width() * 0.1, shape.width() * 0.1);
    p.fillPath(path, m_background);
    p.setClipPath(path);
    const int box = qRound(shape.width() * m_scale->value() / 100.0 * 0.85);
    p.drawImage(0, 0, centred(m_image, px, box));
    return out;
}

// The adaptive foreground: a 108dp canvas, the picture inside the 72dp the launcher shows.
QImage LauncherIconDialog::foreground(int px) const
{
    return centred(m_image, px, qRound(px * 72.0 / 108.0 * m_scale->value() / 100.0));
}

void LauncherIconDialog::refresh()
{
    const qreal dpr = devicePixelRatioF();
    const int px = qRound(kPreview * dpr);
    {
        QImage sw = ResourcePreview::swatch(m_background, QSize(qRound(20 * dpr), qRound(20 * dpr)));
        sw.setDevicePixelRatio(dpr);
        m_color->setIcon(QIcon(QPixmap::fromImage(sw)));
        m_color->setText(m_background.name(QColor::HexRgb).toUpper());
    }
    // Adaptive previews: background + foreground on 108dp, the middle 72dp masked.
    const QImage fg = foreground(qRound(px * 1.5));
    const QStringList masks{QStringLiteral("circle"), QStringLiteral("squircle"), QStringLiteral("rounded")};
    for (int n = 0; n < 5; ++n) {
        QImage img(px, px, QImage::Format_ARGB32_Premultiplied);
        img.fill(Qt::transparent);
        if (n < 3) {
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            QPainterPath path;
            const QRectF r(0, 0, px, px);
            if (masks[n] == QLatin1String("circle"))
                path.addEllipse(r);
            else if (masks[n] == QLatin1String("squircle"))
                path.addRoundedRect(r, px * 0.36, px * 0.36);
            else
                path.addRoundedRect(r, px * 0.18, px * 0.18);
            p.setClipPath(path);
            p.fillRect(r, m_background);
            p.drawImage(-px / 4, -px / 4, fg);
            if (!m_adaptive->isChecked())
                p.fillRect(r, QColor(128, 128, 128, 160)); // not written: greyed out
        } else {
            img = legacy(px, n == 4);
            if (n == 4 && !m_round->isChecked()) {
                QPainter p(&img);
                p.setCompositionMode(QPainter::CompositionMode_SourceAtop);
                p.fillRect(img.rect(), QColor(128, 128, 128, 160));
            }
        }
        img.setDevicePixelRatio(dpr);
        m_previews[n]->setPixmap(QPixmap::fromImage(img));
    }
    m_monochrome->setEnabled(m_adaptive->isChecked());
    // What will be written, replaced and removed.
    const Output o = output(false);
    QStringList replaced;
    for (const auto &p : o.pictures)
        if (QFileInfo::exists(p.first))
            replaced << QDir(m_resDir).relativeFilePath(p.first);
    for (const auto &x : o.xml)
        if (QFileInfo::exists(x.first))
            replaced << QDir(m_resDir).relativeFilePath(x.first);
    QStringList removed;
    for (const QString &r : o.remove)
        removed << QDir(m_resDir).relativeFilePath(r);
    QString files = tr("Writes %n file(s) into res/", nullptr, int(o.pictures.size() + o.xml.size()));
    if (!o.colorName.isEmpty())
        files += tr(" and the colour @color/%1 (values/%1.xml)").arg(o.colorName);
    files += QLatin1Char('.');
    if (!replaced.isEmpty())
        files += QLatin1Char('\n') + tr("Replaced: %1").arg(replaced.join(QStringLiteral(", ")));
    if (!removed.isEmpty())
        files += QLatin1Char('\n') + tr("Removed (same names, other formats, which would clash): %1").arg(removed.join(QStringLiteral(", ")));
    m_files->setText(m_image.isNull() ? QString() : files);
    QString problem;
    if (m_image.isNull())
        problem = m_source->text().isEmpty() ? tr("Choose a picture.") : tr("The picture cannot be read.");
    else if (!m_adaptive->isChecked())
        for (const QString &folder : {QStringLiteral("mipmap-anydpi-v26"), QStringLiteral("mipmap-anydpi")})
            if (QFileInfo::exists(m_resDir + QLatin1Char('/') + folder + QLatin1Char('/') + m_name + QStringLiteral(".xml")))
                problem = tr("%1/%2.xml stays: Android 8 and newer keep showing that adaptive icon, not the new pictures.").arg(folder, m_name);
    m_problem->setText(problem);
    m_ok->setEnabled(!m_image.isNull());
}

LauncherIconDialog::Output LauncherIconDialog::output(bool encode) const
{
    Output o;
    if (m_image.isNull())
        return o;
    QStringList names{m_name};
    if (m_round->isChecked())
        names << m_name + QStringLiteral("_round");
    if (m_adaptive->isChecked())
        names << m_name + QStringLiteral("_foreground");
    for (const auto &d : densities()) {
        const QString folder = m_resDir + QStringLiteral("/mipmap-") + d.first + QLatin1Char('/');
        o.pictures << qMakePair(folder + m_name + QStringLiteral(".png"), encode ? png(legacy(qRound(48 * d.second), false)) : QByteArray());
        if (m_round->isChecked())
            o.pictures << qMakePair(folder + m_name + QStringLiteral("_round.png"), encode ? png(legacy(qRound(48 * d.second), true)) : QByteArray());
        if (m_adaptive->isChecked())
            o.pictures << qMakePair(folder + m_name + QStringLiteral("_foreground.png"), encode ? png(foreground(qRound(108 * d.second))) : QByteArray());
        // ic_launcher.webp beside a new ic_launcher.png would be two resources with one name.
        for (const QFileInfo &fi : QDir(folder).entryInfoList(QDir::Files))
            if (names.contains(fi.fileName().section(QLatin1Char('.'), 0, 0)) && fi.suffix().toLower() != QLatin1String("png"))
                o.remove << fi.absoluteFilePath();
    }
    if (m_adaptive->isChecked()) {
        o.colorName = m_name + QStringLiteral("_background");
        o.color = m_background;
        const QString body = QStringLiteral("<?xml version=\"1.0\" encoding=\"utf-8\"?>\n"
                                            "<adaptive-icon xmlns:android=\"http://schemas.android.com/apk/res/android\">\n"
                                            "    <background android:drawable=\"@color/%1\"/>\n"
                                            "    <foreground android:drawable=\"@mipmap/%2_foreground\"/>\n")
                                 .arg(o.colorName, m_name) +
                             (m_monochrome->isChecked() ? QStringLiteral("    <monochrome android:drawable=\"@mipmap/%1_foreground\"/>\n").arg(m_name) : QString()) +
                             QStringLiteral("</adaptive-icon>\n");
        // Newer projects (minSdk 26 and up) keep it in mipmap-anydpi: write where the icon already is.
        const QString plain = m_resDir + QStringLiteral("/mipmap-anydpi/");
        const QString anydpi = QFileInfo::exists(plain + m_name + QStringLiteral(".xml")) ? plain : m_resDir + QStringLiteral("/mipmap-anydpi-v26/");
        o.xml << qMakePair(anydpi + m_name + QStringLiteral(".xml"), body);
        if (m_round->isChecked())
            o.xml << qMakePair(anydpi + m_name + QStringLiteral("_round.xml"), body);
    }
    return o;
}

void LauncherIconDialog::accept()
{
    if (!m_image.isNull())
        QDialog::accept();
}
