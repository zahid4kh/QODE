#include "android/DrawableGallery.h"

#include "android/ResourceDialogStyle.h"
#include "android/ResourcePreview.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QComboBox>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QSplitter>
#include <QStyledItemDelegate>
#include <QVBoxLayout>

namespace {

const int kCell = 72;
const int kLarge = 240;
const int kCellRadius = 10;
const int kLargeRadius = 16;

enum Role { RoleIndex = Qt::UserRole + 1 };

// The variant shown for a resource: an adaptive icon or vector first, else the densest bitmap; never a night one.
int bestVariant(const QList<AndroidResources::Item> &decls)
{
    static const QStringList order{QStringLiteral("xxxhdpi"), QStringLiteral("xxhdpi"), QStringLiteral("xhdpi"), QStringLiteral("hdpi"),
                                   QStringLiteral("mdpi"), QStringLiteral("ldpi")};
    int best = 0, bestRank = 1000;
    for (int n = 0; n < decls.size(); ++n) {
        const QStringList parts = decls[n].folder.split(QLatin1Char('-'));
        int rank = parts.contains(QLatin1String("night")) ? 900 : 500;
        if (rank < 900) {
            if (decls[n].file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
                rank = 0;
            else
                for (int k = 0; k < order.size(); ++k)
                    if (parts.contains(order[k]))
                        rank = k + 1;
        }
        if (rank < bestRank) {
            bestRank = rank;
            best = n;
        }
    }
    return best;
}

// The picture centred on a checkerboard tile with rounded corners (transparency stays visible on any theme).
QPixmap onCheckerboard(const QImage &image, int logical, qreal dpr, int radius)
{
    const int px = qRound(logical * dpr);
    QImage canvas(px, px, QImage::Format_ARGB32_Premultiplied);
    canvas.fill(Qt::transparent);
    QPainter p(&canvas);
    p.setRenderHint(QPainter::Antialiasing);
    QPainterPath clip;
    clip.addRoundedRect(QRectF(canvas.rect()), radius * dpr, radius * dpr);
    p.setClipPath(clip);
    ResourcePreview::checkerboard(&p, canvas.rect(), qRound(8 * dpr));
    if (!image.isNull())
        p.drawImage((px - image.width()) / 2, (px - image.height()) / 2, image);
    p.end();
    QPixmap pm = QPixmap::fromImage(canvas);
    pm.setDevicePixelRatio(dpr);
    return pm;
}

// Grid cells as wide as the grid allows: in icon mode Qt sizes an item's text to the icon's width, which cut every
// name after a few letters.
class CellDelegate : public QStyledItemDelegate
{
public:
    CellDelegate(const QSize &size, QObject *parent)
        : QStyledItemDelegate(parent)
        , m_size(size)
    {
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return m_size; }

private:
    QSize m_size;
};

} // namespace

DrawableGallery::DrawableGallery(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Drawables and Launcher Icons"));
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter by name"));
    m_filter->setClearButtonEnabled(true);
    m_filter->addAction(Icons::tinted(QStringLiteral(":/new-icons/search.svg"), Theme::byName(SettingsManager::instance().theme()).textMuted),
                        QLineEdit::LeadingPosition);
    auto *svg = new QPushButton(tr("Vector from SVG…"), this);
    auto *picture = new QPushButton(tr("Picture…"), this);
    auto *launcher = new QPushButton(tr("Launcher Icon…"), this);
    for (QPushButton *b : {svg, picture, launcher})
        b->setAutoDefault(false);
    auto *top = new QHBoxLayout;
    top->setSpacing(8);
    top->addWidget(m_filter, 1);
    top->addSpacing(4);
    top->addWidget(svg);
    top->addWidget(picture);
    top->addWidget(launcher);

    m_grid = new QListWidget(this);
    m_grid->setObjectName(QStringLiteral("grid"));
    m_grid->setViewMode(QListView::IconMode);
    m_grid->setResizeMode(QListView::Adjust);
    m_grid->setMovement(QListView::Static);
    m_grid->setUniformItemSizes(true);
    m_grid->setIconSize(QSize(kCell, kCell));
    m_grid->setGridSize(QSize(kCell + 68, kCell + 42));
    m_grid->setItemDelegate(new CellDelegate(QSize(kCell + 56, kCell + 34), m_grid));
    m_grid->setWordWrap(false);
    m_grid->setTextElideMode(Qt::ElideMiddle); // ic_launcher / ic_launcher_round / ic_launcher_foreground stay apart
    m_grid->setSpacing(6);

    auto *side = new QFrame(this);
    side->setObjectName(QStringLiteral("card"));
    m_title = new QLabel(side);
    m_title->setObjectName(QStringLiteral("dialogTitle"));
    m_title->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_preview = new QLabel(side);
    m_preview->setFixedSize(kLarge, kLarge);
    m_preview->setAlignment(Qt::AlignCenter);
    m_maskRow = new QWidget(side);
    auto *maskLabel = new QLabel(tr("Launcher shape"), m_maskRow);
    maskLabel->setObjectName(QStringLiteral("mutedLabel"));
    m_mask = new QComboBox(m_maskRow);
    m_mask->addItem(tr("Circle"), QStringLiteral("circle"));
    m_mask->addItem(tr("Squircle"), QStringLiteral("squircle"));
    m_mask->addItem(tr("Rounded square"), QStringLiteral("rounded"));
    m_mask->addItem(tr("Square"), QStringLiteral("square"));
    m_mask->setToolTip(tr("The shape a launcher cuts an adaptive icon to"));
    m_mask->setMinimumWidth(SettingsManager::instance().scaled(170));
    auto *maskLay = new QHBoxLayout(m_maskRow);
    maskLay->setContentsMargins(0, 0, 0, 0);
    maskLay->addStretch(1);
    maskLay->addWidget(maskLabel);
    maskLay->addSpacing(6);
    maskLay->addWidget(m_mask);
    maskLay->addStretch(1);
    auto *variantsLabel = new QLabel(tr("VARIANTS"), side);
    variantsLabel->setObjectName(QStringLiteral("sectionLabel"));
    m_variants = new QListWidget(side);
    m_variants->setIconSize(QSize(28, 28));
    m_variants->setMinimumHeight(SettingsManager::instance().scaled(130)); // three or four rows before it scrolls
    m_info = new QLabel(side);
    m_info->setWordWrap(true);
    m_info->setObjectName(QStringLiteral("mutedLabel"));
    m_info->setTextFormat(Qt::RichText);
    m_info->setTextInteractionFlags(Qt::TextSelectableByMouse);
    m_open = new QPushButton(tr("Open"), side);
    m_open->setObjectName(QStringLiteral("primaryBtn"));
    m_reveal = new QPushButton(tr("Show in Explorer"), side);
    m_copy = new QPushButton(tr("Copy R.drawable…"), side);
    for (QPushButton *b : {m_open, m_reveal, m_copy})
        b->setAutoDefault(false);
    auto *buttons = new QHBoxLayout;
    buttons->setSpacing(8);
    buttons->addWidget(m_open);
    buttons->addWidget(m_reveal);
    buttons->addStretch(1);
    buttons->addWidget(m_copy);
    auto *sl = new QVBoxLayout(side);
    sl->setContentsMargins(18, 16, 18, 16);
    sl->setSpacing(10);
    sl->addWidget(m_title);
    sl->addSpacing(2);
    sl->addWidget(m_preview, 0, Qt::AlignHCenter);
    sl->addWidget(m_maskRow);
    sl->addSpacing(4);
    sl->addWidget(variantsLabel);
    sl->addWidget(m_variants, 1);
    sl->addWidget(m_info);
    sl->addSpacing(2);
    sl->addLayout(buttons);

    auto *split = new QSplitter(Qt::Horizontal, this);
    split->setHandleWidth(12);
    split->addWidget(m_grid);
    split->addWidget(side);
    split->setStretchFactor(0, 1);
    split->setChildrenCollapsible(false);
    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(16, 16, 16, 16);
    lay->setSpacing(12);
    lay->addLayout(top);
    lay->addWidget(split, 1);

    connect(m_filter, &QLineEdit::textChanged, this, [this](const QString &f) {
        for (int n = 0; n < m_grid->count(); ++n)
            m_grid->item(n)->setHidden(!f.isEmpty() && !m_grid->item(n)->text().contains(f, Qt::CaseInsensitive));
    });
    connect(m_grid, &QListWidget::currentItemChanged, this, &DrawableGallery::showCurrent);
    connect(m_grid, &QListWidget::itemActivated, this, [this] {
        if (QListWidgetItem *v = m_variants->currentItem())
            emit openRequested(v->data(RoleIndex).toString());
    });
    connect(m_variants, &QListWidget::currentItemChanged, this, &DrawableGallery::showVariant);
    connect(m_variants, &QListWidget::itemActivated, this, [this](QListWidgetItem *it) { emit openRequested(it->data(RoleIndex).toString()); });
    connect(m_mask, &QComboBox::currentIndexChanged, this, &DrawableGallery::showVariant);
    connect(m_open, &QPushButton::clicked, this, [this] {
        if (QListWidgetItem *v = m_variants->currentItem())
            emit openRequested(v->data(RoleIndex).toString());
    });
    connect(m_reveal, &QPushButton::clicked, this, [this] {
        if (QListWidgetItem *v = m_variants->currentItem())
            emit revealRequested(v->data(RoleIndex).toString());
    });
    connect(m_copy, &QPushButton::clicked, this, [this] { QApplication::clipboard()->setText(m_copy->property("ref").toString()); });
    connect(svg, &QPushButton::clicked, this, [this] { emit importRequested(QStringLiteral("svg")); });
    connect(picture, &QPushButton::clicked, this, [this] { emit importRequested(QStringLiteral("picture")); });
    connect(launcher, &QPushButton::clicked, this, [this] { emit importRequested(QStringLiteral("launcher")); });
    ResourceDialogStyle::apply(this);
    // Grid cells: room around the picture, a rounded highlight (after apply: it adds to the dialog's sheet).
    m_grid->setStyleSheet(QStringLiteral("QListWidget#grid { padding: 10px; } QListWidget#grid::item { padding: 6px 4px; margin: 0; border-radius: 10px; }"));
    resize(SettingsManager::instance().scaled(1000), SettingsManager::instance().scaled(780));
}

void DrawableGallery::setItems(const QList<AndroidResources::Item> &items)
{
    m_items = items;
    rebuild();
}

void DrawableGallery::rebuild()
{
    QString keep;
    if (QListWidgetItem *cur = m_grid->currentItem())
        keep = cur->data(Qt::UserRole).toString();
    m_resources.clear();
    m_grid->clear();
    const qreal dpr = devicePixelRatioF();
    const QSize px(qRound(kCell * dpr), qRound(kCell * dpr));
    // Launcher icons first, then drawables; each name once.
    for (const QString &type : {QStringLiteral("mipmap"), QStringLiteral("drawable")}) {
        for (int n = 0; n < m_items.size();) {
            const AndroidResources::Item &first = m_items[n];
            int m = n;
            QList<AndroidResources::Item> decls;
            while (m < m_items.size() && m_items[m].type == first.type && m_items[m].name == first.name) {
                if (!m_items[m].folder.startsWith(QLatin1String("values")))
                    decls << m_items[m];
                ++m;
            }
            n = m;
            if (first.type != type || decls.isEmpty())
                continue;
            const AndroidResources::Item &shown = decls[bestVariant(decls)];
            m_resources << shown;
            QImage img = ResourcePreview::render(shown.file, m_items, px);
            img.setDevicePixelRatio(dpr);
            auto *it = new QListWidgetItem(QIcon(onCheckerboard(img.isNull() ? QImage() : img, kCell, dpr, kCellRadius)), first.name, m_grid);
            it->setData(Qt::UserRole, type + QLatin1Char('/') + first.name);
            it->setData(RoleIndex, int(m_resources.size()) - 1);
            it->setToolTip(QStringLiteral("R.%1.%2 · %3").arg(type, first.name, ResourcePreview::describe(shown.file)));
            if (it->data(Qt::UserRole).toString() == keep)
                m_grid->setCurrentItem(it);
        }
    }
    if (!m_grid->currentItem() && m_grid->count())
        m_grid->setCurrentRow(0);
    if (!m_grid->count())
        showCurrent();
}

void DrawableGallery::select(const QString &type, const QString &name)
{
    for (int n = 0; n < m_grid->count(); ++n)
        if (m_grid->item(n)->data(Qt::UserRole).toString() == type + QLatin1Char('/') + name) {
            m_grid->setCurrentRow(n);
            m_grid->scrollToItem(m_grid->item(n));
            return;
        }
}

void DrawableGallery::showCurrent()
{
    m_variants->clear();
    QListWidgetItem *cur = m_grid->currentItem();
    const int index = cur ? cur->data(RoleIndex).toInt() : -1;
    if (index < 0 || index >= m_resources.size()) {
        m_title->clear();
        m_preview->clear();
        m_info->clear();
        for (QPushButton *b : {m_open, m_reveal, m_copy})
            b->setEnabled(false);
        return;
    }
    const AndroidResources::Item &r = m_resources[index];
    m_title->setText(QStringLiteral("R.%1.%2").arg(r.type, r.name));
    const QString ref = QStringLiteral("R.%1.%2").arg(r.type, AndroidResources::field(r.name));
    m_copy->setText(tr("Copy %1").arg(ref));
    m_copy->setProperty("ref", ref);
    for (QPushButton *b : {m_open, m_reveal, m_copy})
        b->setEnabled(true);
    const qreal dpr = devicePixelRatioF();
    const QSize px(qRound(24 * dpr), qRound(24 * dpr));
    QListWidgetItem *pick = nullptr;
    for (const AndroidResources::Item &i : AndroidResources::find(m_items, r.type, r.name)) {
        if (i.folder.startsWith(QLatin1String("values")))
            continue;
        QImage img = ResourcePreview::render(i.file, m_items, px);
        img.setDevicePixelRatio(dpr);
        auto *v = new QListWidgetItem(QIcon(QPixmap::fromImage(img)), QStringLiteral("%1/%2   ·   %3").arg(i.folder, QFileInfo(i.file).fileName(), ResourcePreview::describe(i.file)),
                                      m_variants);
        v->setData(RoleIndex, i.file);
        if (i.file == r.file)
            pick = v;
    }
    m_variants->setCurrentItem(pick ? pick : m_variants->item(0));
}

void DrawableGallery::showVariant()
{
    QListWidgetItem *v = m_variants->currentItem();
    if (!v) {
        m_preview->clear();
        return;
    }
    const QString file = v->data(RoleIndex).toString();
    const qreal dpr = devicePixelRatioF();
    const QSize px(qRound((kLarge - 16) * dpr), qRound((kLarge - 16) * dpr));
    const QString kind = ResourcePreview::kindOf(file);
    m_maskRow->setVisible(kind == QLatin1String("adaptive-icon"));
    QImage img = kind == QLatin1String("adaptive-icon") ? ResourcePreview::renderAdaptiveIcon(file, m_items, px, m_mask->currentData().toString())
                                                        : ResourcePreview::render(file, m_items, px);
    m_preview->setPixmap(onCheckerboard(img, kLarge, dpr, kLargeRadius));
    QString info = ResourcePreview::describe(file);
    if (img.isNull())
        info += QLatin1Char('\n') + tr("QODE cannot draw this kind of drawable: open it to see its XML.");
    else if (kind == QLatin1String("adaptive-icon"))
        info += QLatin1Char('\n') + tr("Background and foreground on the 108dp canvas; the launcher shows the middle 72dp in its own shape.");
    else if (kind == QLatin1String("animated-vector"))
        info += QLatin1Char('\n') + tr("Drawn as its vector, before the animation starts.");
    else if (kind == QLatin1String("selector") || kind == QLatin1String("level-list"))
        info += QLatin1Char('\n') + tr("Drawn in its default state.");
    m_info->setText(ResourceDialogStyle::spaced(info));
}
