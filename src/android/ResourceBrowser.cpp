#include "android/ResourceBrowser.h"

#include "android/ResourcePreview.h"
#include "android/ResourceXml.h"
#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"

#include <QApplication>
#include <QClipboard>
#include <QDateTime>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QLineEdit>
#include <QMenu>
#include <QMetaMethod>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QTimer>
#include <QToolButton>
#include <QTreeWidget>
#include <QVBoxLayout>

namespace {

enum Role {
    RoleKind = Qt::UserRole + 1, // Kind
    RoleKey,                     // group rows: "<module>/<group>" (open state across rebuilds)
    RoleType,
    RoleName,
    RoleValue,
    RoleBadges,
    RoleCount,
    RoleDecls, // QVariantList of indexes into the data's items
    RoleModule,
};
enum Kind { KModule, KGroup, KResource, KVariant };

struct Group {
    const char *key;
    const char *title;
    QStringList types;
    bool files; // the file folders' resources (else values items)
    const char *icon;
};

// The order of the tree. A values `drawable` item goes with the drawables; styleables are left out (their attrs show).
const QList<Group> &groups()
{
    static const QList<Group> g{
        {"strings", QT_TRANSLATE_NOOP("ResourceBrowser", "Strings"), {QStringLiteral("string")}, false, ":/new-icons/text-quote.svg"},
        {"plurals", QT_TRANSLATE_NOOP("ResourceBrowser", "Plurals"), {QStringLiteral("plurals")}, false, ":/new-icons/text-quote.svg"},
        {"arrays", QT_TRANSLATE_NOOP("ResourceBrowser", "Arrays"), {QStringLiteral("array")}, false, ":/new-icons/text-quote.svg"},
        {"colors", QT_TRANSLATE_NOOP("ResourceBrowser", "Colors"), {QStringLiteral("color")}, false, ":/new-icons/square.svg"},
        {"dimens", QT_TRANSLATE_NOOP("ResourceBrowser", "Dimensions"), {QStringLiteral("dimen")}, false, ":/new-icons/arrow-left-right.svg"},
        {"styles", QT_TRANSLATE_NOOP("ResourceBrowser", "Styles and Themes"), {QStringLiteral("style")}, false, ":/new-icons/sparkles.svg"},
        {"drawables", QT_TRANSLATE_NOOP("ResourceBrowser", "Drawables"), {QStringLiteral("drawable")}, true, ":/new-icons/image.svg"},
        {"mipmaps", QT_TRANSLATE_NOOP("ResourceBrowser", "Launcher Icons"), {QStringLiteral("mipmap")}, true, ":/new-icons/image.svg"},
        {"fonts", QT_TRANSLATE_NOOP("ResourceBrowser", "Fonts"), {QStringLiteral("font")}, true, ":/new-icons/file-text.svg"},
        {"layouts", QT_TRANSLATE_NOOP("ResourceBrowser", "Layouts"), {QStringLiteral("layout")}, true, ":/new-icons/file-code.svg"},
        {"menus", QT_TRANSLATE_NOOP("ResourceBrowser", "Menus"), {QStringLiteral("menu")}, true, ":/new-icons/file-code.svg"},
        {"navigation", QT_TRANSLATE_NOOP("ResourceBrowser", "Navigation"), {QStringLiteral("navigation")}, true, ":/new-icons/route.svg"},
        {"statelists", QT_TRANSLATE_NOOP("ResourceBrowser", "Color State Lists"), {QStringLiteral("color")}, true, ":/new-icons/file-code.svg"},
        {"anims", QT_TRANSLATE_NOOP("ResourceBrowser", "Animations"),
         {QStringLiteral("anim"), QStringLiteral("animator"), QStringLiteral("interpolator"), QStringLiteral("transition")}, true, ":/new-icons/zap.svg"},
        {"raw", QT_TRANSLATE_NOOP("ResourceBrowser", "Raw Files"), {QStringLiteral("raw")}, true, ":/new-icons/file.svg"},
        {"xml", QT_TRANSLATE_NOOP("ResourceBrowser", "XML Files"), {QStringLiteral("xml")}, true, ":/new-icons/file-code.svg"},
        {"other", QT_TRANSLATE_NOOP("ResourceBrowser", "Other Values"),
         {QStringLiteral("bool"), QStringLiteral("integer"), QStringLiteral("fraction"), QStringLiteral("attr"), QStringLiteral("id"),
          QStringLiteral("drawable")},
         false, ":/new-icons/variable.svg"},
    };
    return g;
}

bool isValuesItem(const AndroidResources::Item &i) { return i.folder.startsWith(QLatin1String("values")); }

int groupOf(const AndroidResources::Item &i)
{
    const bool values = isValuesItem(i);
    if (i.type == QLatin1String("styleable") || (!values && i.type == QLatin1String("id")))
        return -1;
    if (values && i.type == QLatin1String("drawable"))
        return 6; // drawables
    const QList<Group> &g = groups();
    for (int n = 0; n < g.size(); ++n)
        if (g[n].files == !values && g[n].types.contains(i.type))
            return n;
    return -1;
}

// A string as it reads in the app (escapes resolved); other values as written.
QString shownValue(const AndroidResources::Item &i)
{
    return i.type == QLatin1String("string") ? ResourceXml::unescape(i.value) : i.value;
}

// "values-de" → "de", "drawable-night-xxhdpi" → "night-xxhdpi", "values" → "".
QString qualifierOf(const QString &folder) { return folder.section(QLatin1Char('-'), 1); }

int densityRank(const QString &folder)
{
    static const QStringList order{QStringLiteral("xxxhdpi"), QStringLiteral("xxhdpi"), QStringLiteral("xhdpi"), QStringLiteral("hdpi"),
                                   QStringLiteral("mdpi"), QStringLiteral("ldpi")};
    const QStringList parts = folder.split(QLatin1Char('-'));
    for (int n = 0; n < order.size(); ++n)
        if (parts.contains(order[n]))
            return n;
    return order.size();
}

int pictureRank(const AndroidResources::Item &i)
{
    if (i.folder.split(QLatin1Char('-')).contains(QLatin1String("night")))
        return 100;
    if (i.file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
        return -1;
    return densityRank(i.folder);
}

class Delegate : public QStyledItemDelegate
{
public:
    explicit Delegate(QObject *parent)
        : QStyledItemDelegate(parent)
    {
        refresh();
        connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, [this] { refresh(); });
    }
    QSize sizeHint(const QStyleOptionViewItem &, const QModelIndex &) const override { return QSize(0, SettingsManager::instance().scaled(24)); }

    void paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const override
    {
        const QRect r = option.rect;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);
        if (option.state & (QStyle::State_Selected | QStyle::State_MouseOver)) {
            p->setPen(Qt::NoPen);
            p->setBrush(option.state & QStyle::State_Selected ? m_theme.selection : m_theme.currentLine);
            p->drawRect(QRect(0, r.top(), option.widget ? option.widget->width() : r.right(), r.height()));
        }
        const int kind = index.data(RoleKind).toInt();
        int left = r.left() + 2;
        int right = r.right() - 6;
        QFont small = option.font;
        small.setPointSizeF(qMax(7.0, small.pointSizeF() - 1.5));
        const QFontMetrics sfm(small);

        if (kind == KModule || kind == KGroup) {
            const QIcon icon = index.data(Qt::DecorationRole).value<QIcon>();
            if (!icon.isNull()) {
                icon.paint(p, QRect(left, r.center().y() - 7, 14, 14));
                left += 20;
            }
            QFont f = option.font;
            f.setWeight(kind == KModule ? QFont::Bold : QFont::DemiBold);
            const QFontMetrics fm(f);
            const QString title = index.data(Qt::DisplayRole).toString();
            const int w = qMin(fm.horizontalAdvance(title) + 2, qMax(0, right - left));
            p->setFont(f);
            p->setPen(m_theme.editorFg);
            p->drawText(QRect(left, r.top(), w, r.height()), Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(title, Qt::ElideRight, w));
            left += w + 6;
            p->setFont(small);
            p->setPen(m_theme.textMuted);
            p->drawText(QRect(left, r.top(), qMax(0, right - left), r.height()), Qt::AlignVCenter | Qt::AlignLeft,
                        QString::number(index.data(RoleCount).toInt()));
            p->restore();
            return;
        }

        // Badges on the right: the folders that vary the resource (up to three, then +N).
        const QStringList badges = index.data(RoleBadges).toStringList();
        QStringList shown = badges.mid(0, badges.size() > 3 ? 2 : 3);
        if (badges.size() > 3)
            shown << QStringLiteral("+%1").arg(badges.size() - 2);
        QColor badgeBg = m_theme.accent;
        badgeBg.setAlpha(m_theme.dark ? 48 : 36);
        for (int n = int(shown.size()) - 1; n >= 0 && right - left > 80; --n) {
            const int w = sfm.horizontalAdvance(shown[n]) + 10;
            const QRect pill(right - w, r.center().y() - 8, w, 16);
            p->setPen(Qt::NoPen);
            p->setBrush(badgeBg);
            p->drawRoundedRect(pill, 4, 4);
            p->setFont(small);
            p->setPen(m_theme.accent);
            p->drawText(pill, Qt::AlignCenter, shown[n]);
            right = pill.left() - 4;
        }

        const QIcon icon = index.data(Qt::DecorationRole).value<QIcon>();
        if (!icon.isNull()) {
            icon.paint(p, QRect(left, r.center().y() - 8, 16, 16));
            left += 22;
        }
        QFont nf = option.font;
        if (kind == KVariant)
            nf = small;
        const QFontMetrics nfm(nf);
        const QString name = index.data(Qt::DisplayRole).toString();
        const int nameW = qMin(nfm.horizontalAdvance(name) + 2, qMax(0, right - left));
        p->setFont(nf);
        p->setPen(kind == KVariant ? m_theme.accent : m_theme.editorFg);
        p->drawText(QRect(left, r.top(), nameW, r.height()), Qt::AlignVCenter | Qt::AlignLeft, nfm.elidedText(name, Qt::ElideRight, nameW));
        left += nameW + 8;
        const QString value = index.data(RoleValue).toString();
        if (!value.isEmpty() && right - left > 16) {
            p->setFont(small);
            p->setPen(m_theme.textMuted);
            p->drawText(QRect(left, r.top(), right - left, r.height()), Qt::AlignVCenter | Qt::AlignLeft,
                        sfm.elidedText(value, Qt::ElideRight, right - left));
        }
        p->restore();
    }

private:
    void refresh() { m_theme = Theme::byName(SettingsManager::instance().theme()); }
    Theme m_theme;
};

QToolButton *iconButton(QWidget *parent, const QString &icon, const QString &tip)
{
    auto *b = new QToolButton(parent);
    b->setObjectName(QStringLiteral("findBtn"));
    Icons::bind(b, icon);
    b->setToolTip(tip);
    b->setCursor(Qt::PointingHandCursor);
    b->setAutoRaise(true);
    b->setFixedSize(24, 24);
    b->setStyleSheet(QStringLiteral("QToolButton { padding: 0; }"));
    return b;
}

} // namespace

ResourceBrowser::ResourceBrowser(QWidget *parent)
    : QWidget(parent)
{
    m_filter = new QLineEdit(this);
    m_filter->setPlaceholderText(tr("Filter resources"));
    m_filter->setClearButtonEnabled(true);
    m_table = iconButton(this, QStringLiteral(":/new-icons/table.svg"), tr("Strings and Translations"));
    m_add = iconButton(this, QStringLiteral(":/new-icons/plus.svg"), tr("Add a Resource"));
    auto *row = new QHBoxLayout;
    row->setContentsMargins(6, 4, 6, 4);
    row->setSpacing(3);
    row->addWidget(m_filter, 1);
    row->addWidget(m_table);
    row->addWidget(m_add);

    m_tree = new QTreeWidget(this);
    m_tree->setHeaderHidden(true);
    m_tree->setColumnCount(1);
    m_tree->setUniformRowHeights(true);
    m_tree->setMouseTracking(true);
    m_tree->setFrameShape(QFrame::NoFrame);
    m_tree->setItemDelegate(new Delegate(m_tree));
    m_tree->setContextMenuPolicy(Qt::CustomContextMenu);
    m_tree->setExpandsOnDoubleClick(true);

    auto *lay = new QVBoxLayout(this);
    lay->setContentsMargins(0, 0, 0, 0);
    lay->setSpacing(0);
    lay->addLayout(row);
    lay->addWidget(m_tree, 1);

    m_poll = new QTimer(this);
    m_poll->setInterval(2000);
    connect(m_poll, &QTimer::timeout, this, &ResourceBrowser::refresh);
    connect(m_filter, &QLineEdit::textChanged, this, &ResourceBrowser::applyFilter);
    connect(m_add, &QToolButton::clicked, this, &ResourceBrowser::showAddMenu);
    connect(m_table, &QToolButton::clicked, this, [this] { emit tableRequested(QStringLiteral("string"), moduleDirOf(m_tree->currentItem())); });
    connect(m_tree, &QTreeWidget::customContextMenuRequested, this, &ResourceBrowser::showMenu);
    connect(m_tree, &QTreeWidget::itemExpanded, this, [this](QTreeWidgetItem *it) {
        if (m_filter->text().isEmpty() && !it->data(0, RoleKey).toString().isEmpty())
            m_expanded.insert(it->data(0, RoleKey).toString());
    });
    connect(m_tree, &QTreeWidget::itemCollapsed, this, [this](QTreeWidgetItem *it) {
        if (m_filter->text().isEmpty())
            m_expanded.remove(it->data(0, RoleKey).toString());
    });
    connect(m_tree, &QTreeWidget::itemActivated, this, [this](QTreeWidgetItem *it) {
        const int kind = it->data(0, RoleKind).toInt();
        if (kind != KResource && kind != KVariant)
            return;
        const QList<AndroidResources::Item> decls = declarationsOf(it);
        if (!decls.isEmpty())
            emit openRequested(decls.first().file, decls.first().line, decls.first().name);
    });
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, [this] {
        m_icons.clear();
        m_signature = 0;
        if (isVisible())
            refresh();
    });
    m_table->setVisible(false);
}

void ResourceBrowser::setSource(std::function<Data()> source)
{
    m_source = std::move(source);
    m_signature = 0;
    if (isVisible())
        refresh();
}

void ResourceBrowser::clear()
{
    m_source = nullptr;
    m_data = {};
    m_signature = 0;
    m_tree->clear();
}

void ResourceBrowser::showEvent(QShowEvent *e)
{
    QWidget::showEvent(e);
    m_table->setVisible(isSignalConnected(QMetaMethod::fromSignal(&ResourceBrowser::tableRequested)));
    refresh();
    m_poll->start();
}

void ResourceBrowser::hideEvent(QHideEvent *e)
{
    QWidget::hideEvent(e);
    m_poll->stop();
}

void ResourceBrowser::refresh()
{
    if (!m_source)
        return;
    Data d = m_source();
    // The tree changes when a declaration, a value or a picture file does.
    size_t sig = qHash(d.items.size());
    for (const AndroidResources::Item &i : std::as_const(d.items)) {
        sig = sig * 31 + qHash(i.type) + 3 * qHash(i.name) + 7 * qHash(i.file) + 11 * qHash(i.value) + 13 * size_t(i.line);
        if (!isValuesItem(i) && (i.type == QLatin1String("drawable") || i.type == QLatin1String("mipmap")))
            sig = sig * 31 + size_t(QFileInfo(i.file).lastModified().toMSecsSinceEpoch());
    }
    for (const Module &m : std::as_const(d.modules))
        sig = sig * 31 + qHash(m.dir);
    if (m_built && sig == m_signature)
        return;
    m_signature = sig;
    m_data = std::move(d);
    rebuild();
}

QIcon ResourceBrowser::iconFor(const AndroidResources::Item &item)
{
    const qreal dpr = devicePixelRatioF();
    const QSize px(qRound(16 * dpr), qRound(16 * dpr));
    if (item.type == QLatin1String("color") && isValuesItem(item)) {
        const QColor c = AndroidResources::resolveColor(m_data.items, item.value);
        if (!c.isValid())
            return {};
        const QString key = QStringLiteral("color:") + c.name(QColor::HexArgb);
        if (!m_icons.contains(key)) {
            QImage img = ResourcePreview::swatch(c, px);
            img.setDevicePixelRatio(dpr);
            m_icons[key].icon = QIcon(QPixmap::fromImage(img));
        }
        return m_icons.value(key).icon;
    }
    if (isValuesItem(item) || (item.type != QLatin1String("drawable") && item.type != QLatin1String("mipmap")))
        return {};
    const qint64 stamp = QFileInfo(item.file).lastModified().toMSecsSinceEpoch();
    CachedIcon &c = m_icons[item.file];
    if (c.stamp != stamp) {
        c.stamp = stamp;
        const QImage drawn = ResourcePreview::render(item.file, m_data.items, px);
        QImage img;
        if (!drawn.isNull()) { // on the transparency pattern, so a black icon shows in a dark theme
            img = QImage(px, QImage::Format_ARGB32_Premultiplied);
            img.fill(Qt::transparent);
            QPainter p(&img);
            p.setRenderHint(QPainter::Antialiasing);
            QPainterPath clip;
            clip.addRoundedRect(QRectF(QPointF(0, 0), QSizeF(px)), 2 * dpr, 2 * dpr);
            p.setClipPath(clip);
            ResourcePreview::checkerboard(&p, img.rect(), qMax(2, px.width() / 4));
            p.drawImage(0, 0, drawn);
        }
        img.setDevicePixelRatio(dpr);
        c.icon = img.isNull() ? QIcon() : QIcon(QPixmap::fromImage(img));
        c.kind.clear();
    }
    return c.icon;
}

QString ResourceBrowser::kindFor(const AndroidResources::Item &item)
{
    if (!item.file.endsWith(QLatin1String(".xml"), Qt::CaseInsensitive))
        return QFileInfo(item.file).fileName().endsWith(QLatin1String(".9.png"), Qt::CaseInsensitive) ? QStringLiteral("9-patch")
                                                                                                    : QFileInfo(item.file).suffix().toLower();
    if (item.type != QLatin1String("drawable") && item.type != QLatin1String("mipmap"))
        return QStringLiteral("xml");
    iconFor(item); // brings the cache entry up to date
    CachedIcon &c = m_icons[item.file];
    if (c.kind.isEmpty())
        c.kind = ResourcePreview::kindOf(item.file);
    return c.kind;
}

void ResourceBrowser::rebuild()
{
    m_built = true;
    const Theme t = Theme::byName(SettingsManager::instance().theme());
    const QString currentKey = m_tree->currentItem() ? m_tree->currentItem()->data(0, RoleKey).toString() : QString();
    m_tree->setUpdatesEnabled(false);
    m_tree->clear();
    // Modules with resources; a module level only when more than one has any.
    QList<int> moduleOf(m_data.items.size(), -1);
    QSet<int> used;
    for (int n = 0; n < m_data.items.size(); ++n) {
        int best = -1;
        for (int m = 0; m < m_data.modules.size(); ++m) {
            const QString dir = m_data.modules[m].dir + QLatin1Char('/');
            if (m_data.items[n].file.startsWith(dir) && (best < 0 || m_data.modules[m].dir.size() > m_data.modules[best].dir.size()))
                best = m;
        }
        moduleOf[n] = best;
        used.insert(best);
    }
    const bool perModule = used.size() > 1;
    QList<int> moduleOrder = used.values();
    std::sort(moduleOrder.begin(), moduleOrder.end());
    QTreeWidgetItem *restore = nullptr;
    for (int m : std::as_const(moduleOrder)) {
        const QString moduleName = m >= 0 ? m_data.modules[m].name : QString();
        const QString moduleDir = m >= 0 ? m_data.modules[m].dir : QString();
        QTreeWidgetItem *parent = nullptr;
        if (perModule) {
            parent = new QTreeWidgetItem(m_tree);
            parent->setText(0, moduleName.isEmpty() ? tr("(other)") : moduleName);
            parent->setData(0, RoleKind, KModule);
            parent->setData(0, RoleKey, moduleName);
            parent->setData(0, RoleModule, moduleDir);
            parent->setIcon(0, Icons::tinted(QStringLiteral(":/new-icons/package.svg"), t.textMuted));
        }
        int total = 0;
        for (int g = 0; g < groups().size(); ++g) {
            // Items of this group and module, in the index's order (type, name, default folder first).
            QList<int> idx;
            for (int n = 0; n < m_data.items.size(); ++n)
                if (moduleOf[n] == m && groupOf(m_data.items[n]) == g)
                    idx << n;
            if (idx.isEmpty())
                continue;
            const Group &grp = groups()[g];
            auto *gi = parent ? new QTreeWidgetItem(parent) : new QTreeWidgetItem(m_tree);
            gi->setText(0, tr(grp.title));
            gi->setData(0, RoleKind, KGroup);
            gi->setData(0, RoleKey, moduleName + QLatin1Char('/') + QLatin1String(grp.key));
            gi->setData(0, RoleType, grp.types.first());
            gi->setData(0, RoleModule, moduleDir);
            if (grp.icon)
                gi->setIcon(0, Icons::tinted(QLatin1String(grp.icon), t.textMuted));
            int count = 0;
            for (int a = 0; a < idx.size();) {
                const AndroidResources::Item &first = m_data.items[idx[a]];
                int b = a;
                QVariantList decls;
                QStringList badges;
                while (b < idx.size() && m_data.items[idx[b]].type == first.type && m_data.items[idx[b]].name == first.name) {
                    decls << idx[b];
                    const QString q = qualifierOf(m_data.items[idx[b]].folder);
                    if (!q.isEmpty() && !badges.contains(q))
                        badges << q;
                    ++b;
                }
                a = b;
                ++count;
                auto *ri = new QTreeWidgetItem(gi);
                ri->setText(0, first.name);
                ri->setData(0, RoleKind, KResource);
                ri->setData(0, RoleType, first.type);
                ri->setData(0, RoleName, first.name);
                ri->setData(0, RoleDecls, decls);
                ri->setData(0, RoleBadges, badges);
                ri->setData(0, RoleModule, moduleDir);
                ri->setData(0, RoleKey, moduleName + QLatin1Char('/') + first.type + QLatin1Char('/') + first.name);
                // The picture: the default declaration's, for launcher icons and bitmaps the densest one's.
                int pic = decls.first().toInt();
                if (grp.files) // an adaptive icon or vector first, else the densest bitmap; not a night variant
                    for (const QVariant &v : std::as_const(decls))
                        if (pictureRank(m_data.items[v.toInt()]) < pictureRank(m_data.items[pic]))
                            pic = v.toInt();
                const QIcon icon = iconFor(m_data.items[pic]);
                ri->setIcon(0, icon.isNull() && grp.icon ? Icons::tinted(QLatin1String(grp.icon), t.textMuted) : icon);
                QString value = shownValue(first);
                if (grp.files)
                    value = kindFor(m_data.items[pic]);
                ri->setData(0, RoleValue, value);
                QStringList tip{QStringLiteral("<b>R.%1.%2</b>").arg(first.type, AndroidResources::field(first.name))};
                for (const QVariant &v : std::as_const(decls)) {
                    const AndroidResources::Item &i = m_data.items[v.toInt()];
                    tip << QStringLiteral("%1/%2%3").arg(i.folder, QFileInfo(i.file).fileName(),
                                                         i.value.isEmpty() ? QString() : QStringLiteral(": ") + i.value.toHtmlEscaped());
                }
                ri->setToolTip(0, tip.join(QStringLiteral("<br>")));
                if (decls.size() > 1)
                    for (const QVariant &v : std::as_const(decls)) {
                        const AndroidResources::Item &i = m_data.items[v.toInt()];
                        auto *vi = new QTreeWidgetItem(ri);
                        const QString q = qualifierOf(i.folder);
                        vi->setText(0, q.isEmpty() ? tr("default") : q);
                        vi->setData(0, RoleKind, KVariant);
                        vi->setData(0, RoleType, i.type);
                        vi->setData(0, RoleName, i.name);
                        vi->setData(0, RoleDecls, QVariantList{v});
                        vi->setData(0, RoleModule, moduleDir);
                        vi->setData(0, RoleValue, grp.files ? QFileInfo(i.file).fileName() : shownValue(i));
                        vi->setToolTip(0, QStringLiteral("%1/%2").arg(i.folder, QFileInfo(i.file).fileName()));
                        if (grp.files || i.type == QLatin1String("color"))
                            vi->setIcon(0, iconFor(i));
                    }
                if (ri->data(0, RoleKey).toString() == currentKey)
                    restore = ri;
            }
            gi->setData(0, RoleCount, count);
            total += count;
            gi->setExpanded(m_expanded.contains(gi->data(0, RoleKey).toString()));
        }
        if (parent) {
            parent->setData(0, RoleCount, total);
            parent->setExpanded(!m_expanded.contains(QStringLiteral("!") + moduleName));
        }
    }
    if (restore)
        m_tree->setCurrentItem(restore);
    applyFilter();
    m_tree->setUpdatesEnabled(true);
}

void ResourceBrowser::applyFilter()
{
    const QString f = m_filter->text().trimmed();
    std::function<bool(QTreeWidgetItem *)> visit = [&](QTreeWidgetItem *it) -> bool {
        const int kind = it->data(0, RoleKind).toInt();
        if (kind == KResource) {
            bool match = f.isEmpty() || it->text(0).contains(f, Qt::CaseInsensitive) ||
                         it->data(0, RoleValue).toString().contains(f, Qt::CaseInsensitive);
            for (int c = 0; !match && c < it->childCount(); ++c)
                match = it->child(c)->data(0, RoleValue).toString().contains(f, Qt::CaseInsensitive);
            it->setHidden(!match);
            return match;
        }
        bool any = false;
        for (int c = 0; c < it->childCount(); ++c)
            any = visit(it->child(c)) || any;
        it->setHidden(!any);
        if (!f.isEmpty() && any)
            it->setExpanded(true);
        else if (f.isEmpty() && kind == KGroup)
            it->setExpanded(m_expanded.contains(it->data(0, RoleKey).toString()));
        return any;
    };
    for (int n = 0; n < m_tree->topLevelItemCount(); ++n)
        visit(m_tree->topLevelItem(n));
}

QList<AndroidResources::Item> ResourceBrowser::declarationsOf(QTreeWidgetItem *item) const
{
    QList<AndroidResources::Item> out;
    if (!item)
        return out;
    for (const QVariant &v : item->data(0, RoleDecls).toList())
        if (v.toInt() < m_data.items.size())
            out << m_data.items[v.toInt()];
    return out;
}

QString ResourceBrowser::moduleDirOf(QTreeWidgetItem *item) const
{
    return item ? item->data(0, RoleModule).toString() : QString();
}

void ResourceBrowser::showAddMenu()
{
    QMenu menu(this);
    const QString module = moduleDirOf(m_tree->currentItem());
    auto add = [&](const QString &label, const QString &kind) {
        connect(menu.addAction(label), &QAction::triggered, this, [this, kind, module] { emit addRequested(kind, module); });
    };
    add(tr("String…"), QStringLiteral("string"));
    add(tr("Color…"), QStringLiteral("color"));
    add(tr("Dimension…"), QStringLiteral("dimen"));
    add(tr("Boolean…"), QStringLiteral("bool"));
    add(tr("Integer…"), QStringLiteral("integer"));
    if (isSignalConnected(QMetaMethod::fromSignal(&ResourceBrowser::galleryRequested))) {
        menu.addSeparator();
        add(tr("Vector Icon from SVG…"), QStringLiteral("svg"));
        add(tr("Picture…"), QStringLiteral("picture"));
        add(tr("Launcher Icon…"), QStringLiteral("launcher"));
    }
    menu.exec(m_add->mapToGlobal(QPoint(0, m_add->height())));
}

void ResourceBrowser::showMenu(const QPoint &pos)
{
    QTreeWidgetItem *it = m_tree->itemAt(pos);
    if (!it)
        return;
    const int kind = it->data(0, RoleKind).toInt();
    const QString type = it->data(0, RoleType).toString();
    const QString name = it->data(0, RoleName).toString();
    const QString module = moduleDirOf(it);
    const QList<AndroidResources::Item> decls = declarationsOf(it);
    auto connected = [this](auto signal) { return isSignalConnected(QMetaMethod::fromSignal(signal)); };
    QMenu menu(this);
    const bool stringish = type == QLatin1String("string") || type == QLatin1String("plurals");
    const bool tabular = stringish || type == QLatin1String("color") || type == QLatin1String("dimen");
    if (kind == KGroup || kind == KModule) {
        static const QStringList addable{QStringLiteral("string"), QStringLiteral("color"), QStringLiteral("dimen"), QStringLiteral("bool")};
        const bool files = it->data(0, RoleKey).toString().endsWith(QLatin1String("/statelists"));
        if (kind == KGroup && addable.contains(type) && !files)
            connect(menu.addAction(tr("Add…")), &QAction::triggered, this, [this, type, module] { emit addRequested(type, module); });
        if (kind == KGroup && tabular && !files && connected(&ResourceBrowser::tableRequested))
            connect(menu.addAction(stringish ? tr("Open Strings and Translations") : tr("Open as Table")), &QAction::triggered, this,
                    [this, type, module] { emit tableRequested(type, module); });
        if (kind == KGroup && (type == QLatin1String("drawable") || type == QLatin1String("mipmap")) && connected(&ResourceBrowser::galleryRequested))
            connect(menu.addAction(tr("Open Gallery")), &QAction::triggered, this, [this, module] { emit galleryRequested(module); });
        menu.addSeparator();
        connect(menu.addAction(tr("Expand All")), &QAction::triggered, m_tree, &QTreeWidget::expandAll);
        connect(menu.addAction(tr("Collapse All")), &QAction::triggered, m_tree, &QTreeWidget::collapseAll);
        menu.exec(m_tree->viewport()->mapToGlobal(pos));
        return;
    }
    if (decls.isEmpty())
        return;
    const AndroidResources::Item first = decls.first();
    connect(menu.addAction(tr("Open")), &QAction::triggered, this, [this, first] { emit openRequested(first.file, first.line, first.name); });
    menu.addSeparator();
    const QString rField = QStringLiteral("R.%1.%2").arg(type, AndroidResources::field(name));
    connect(menu.addAction(tr("Copy %1").arg(rField)), &QAction::triggered, this, [rField] { QApplication::clipboard()->setText(rField); });
    if (type != QLatin1String("styleable")) {
        const QString xmlRef = (type == QLatin1String("attr") ? QStringLiteral("?attr/") : QStringLiteral("@%1/").arg(type)) + name;
        connect(menu.addAction(tr("Copy %1").arg(xmlRef)), &QAction::triggered, this, [xmlRef] { QApplication::clipboard()->setText(xmlRef); });
    }
    const bool values = isValuesItem(first);
    if (values && tabular && connected(&ResourceBrowser::tableRequested)) {
        menu.addSeparator();
        connect(menu.addAction(stringish ? tr("Open in Strings and Translations") : tr("Open in Table")), &QAction::triggered, this,
                [this, type, module] { emit tableRequested(type, module); });
    }
    if (kind == KResource && (connected(&ResourceBrowser::usagesRequested) || connected(&ResourceBrowser::renameRequested))) {
        menu.addSeparator();
        if (connected(&ResourceBrowser::usagesRequested))
            connect(menu.addAction(tr("Find Usages")), &QAction::triggered, this, [this, type, name] { emit usagesRequested(type, name); });
        if (connected(&ResourceBrowser::renameRequested))
            connect(menu.addAction(tr("Rename…")), &QAction::triggered, this, [this, type, name] { emit renameRequested(type, name); });
    }
    menu.addSeparator();
    connect(menu.addAction(kind == KVariant ? tr("Delete This Variant…") : tr("Delete…")), &QAction::triggered, this,
            [this, decls] { emit deleteRequested(decls); });
    connect(menu.addAction(tr("Show in Explorer")), &QAction::triggered, this, [this, first] { emit revealRequested(first.file); });
    menu.exec(m_tree->viewport()->mapToGlobal(pos));
}
