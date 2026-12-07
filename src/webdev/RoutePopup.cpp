#include "RoutePopup.h"

#include "settings/Icons.h"
#include "settings/Theme.h"

#include <QAbstractScrollArea>
#include <QApplication>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QHelpEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QLineEdit>
#include <QMouseEvent>
#include <QPainter>
#include <QPainterPath>
#include <QPushButton>
#include <QScreen>
#include <QScrollBar>
#include <QStackedWidget>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

namespace {
const int kMaxListHeight = 440;

QString kindIcon(WebRoute::Kind k)
{
    switch (k) {
    case WebRoute::Kind::Api: return QStringLiteral(":/new-icons/server.svg");
    case WebRoute::Kind::File: return QStringLiteral(":/new-icons/file-code.svg");
    default: return QStringLiteral(":/new-icons/file.svg");
    }
}

QString kindTitle(WebRoute::Kind k, int n)
{
    switch (k) {
    case WebRoute::Kind::Api: return n == 1 ? QStringLiteral("1 API route") : QStringLiteral("%1 API routes").arg(n);
    case WebRoute::Kind::File: return n == 1 ? QStringLiteral("1 file") : QStringLiteral("%1 files").arg(n);
    default: return n == 1 ? QStringLiteral("1 page") : QStringLiteral("%1 pages").arg(n);
    }
}

// "[[...slug]]" → the chip's text: "slug…?" etc.
QString chipText(const WebRoutes::Param &p)
{
    QString s = p.name;
    if (p.rest)
        s += QStringLiteral("…");
    if (p.optional)
        s += QLatin1Char('?');
    return s;
}

const QRegularExpression &tokenRe()
{
    static const QRegularExpression re(QStringLiteral(R"(\[\[?(?:\.\.\.)?[^\[\]]+\]\]?)"));
    return re;
}
} // namespace

// The list itself: painted rows (section headers, routes, messages) in a scroll area.
class RouteList : public QAbstractScrollArea
{
    Q_OBJECT
public:
    struct Row
    {
        enum Type { Header, Sub, Route, Message } type = Message;
        QString left, right;
        WebRoute route;
        int shared = 0;     // leading segments the route shares with the route above it (drawn dimmer)
        bool match = false; // the typed URL path is this dynamic route
        QString extra;      // a header's folder or files
    };

    explicit RouteList(QWidget *parent) : QAbstractScrollArea(parent)
    {
        setFrameShape(QFrame::NoFrame);
        setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
        setFocusPolicy(Qt::NoFocus);
        viewport()->setMouseTracking(true);
        viewport()->setAutoFillBackground(false);
    }

    Theme theme;
    QList<WebRouteSet> sets;
    QString filter, current;

    void rebuild()
    {
        rows.clear();
        const QString f = filter.trimmed();
        const bool concrete = f.startsWith(QLatin1Char('/')) && !f.contains(QLatin1Char(' '));
        const QString concretePath = f.section(QLatin1Char('?'), 0, 0).section(QLatin1Char('#'), 0, 0);
        const QStringList words = f.toLower().split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (sets.isEmpty()) {
            rows << Row{Row::Header, tr("No routes found"), QString(), {}, 0, false, QString()};
            for (const QString &line : {tr("QODE looks for file-based routing (Next.js, Nuxt, SvelteKit, Astro, Remix, React Router,"),
                                        tr("TanStack, SolidStart, Qwik, Gatsby), for routes declared in code (<Route path>, { path: … })"),
                                        tr("and for HTML files. Type a path and press Enter to open it.")})
                rows << Row{Row::Message, line, QString(), {}, 0, false, QString()};
            finish();
            return;
        }
        int shown = 0;
        for (const WebRouteSet &set : std::as_const(sets)) {
            QList<Row> found;
            QHash<int, int> perKind;
            for (const WebRoute &r : set.routes)
                ++perKind[int(r.kind)];
            for (const WebRoute &r : set.routes) {
                const QString hay = (r.path + QLatin1Char(' ') + r.file).toLower();
                const bool dynamicMatch = concrete && r.path.contains(QLatin1Char('[')) && WebRoutes::regex(r.path).match(concretePath).hasMatch();
                bool ok = std::all_of(words.cbegin(), words.cend(), [&hay](const QString &w) { return hay.contains(w); });
                if (!ok && !dynamicMatch)
                    continue;
                Row row{Row::Route, QString(), QString(), r, 0, dynamicMatch, QString()};
                found << row;
            }
            QStringList counts;
            for (int k = 0; k < 3; ++k)
                if (perKind.value(k))
                    counts << kindTitle(WebRoute::Kind(k), perKind.value(k));
            if (!words.isEmpty() && found.isEmpty())
                continue;
            Row header{Row::Header, set.source, counts.join(QStringLiteral(", ")), {}, 0, false, QString()};
            header.extra = set.where;
            rows << header;
            if (set.routes.isEmpty()) {
                rows << Row{Row::Message, set.fromCode ? tr("No routes declared in code were found.") : tr("No pages here yet."), QString(), {}, 0, false, QString()};
                continue;
            }
            // Dynamic routes the typed path matches go first.
            std::stable_partition(found.begin(), found.end(), [](const Row &r) { return r.match; });
            int kind = -1;
            QStringList prev;
            for (Row &row : found) {
                if (int(row.route.kind) != kind) {
                    if (kind != -1 || row.route.kind != WebRoute::Kind::Page)
                        rows << Row{Row::Sub, row.route.kind == WebRoute::Kind::Api ? tr("API routes") : row.route.kind == WebRoute::Kind::File ? tr("Files") : tr("Pages"),
                                    QString(), {}, 0, false, QString()};
                    kind = int(row.route.kind);
                    prev.clear();
                }
                const QStringList segs = row.route.path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
                int shared = 0;
                while (shared < segs.size() - 1 && shared < prev.size() && segs.at(shared) == prev.at(shared))
                    ++shared;
                row.shared = shared;
                prev = segs;
                rows << row;
                ++shown;
            }
        }
        if (shown == 0 && !f.isEmpty()) {
            rows.clear();
            rows << Row{Row::Message, tr("No route matches “%1”. Enter opens it as typed.").arg(f), QString(), {}, 0, false, QString()};
        }
        finish();
    }

    int contentHeight() const { return total; }
    int selectedRow() const { return selected; }
    const Row *selectedRoute() const { return selected >= 0 && selected < rows.size() ? &rows.at(selected) : nullptr; }

    void selectCurrent()
    {
        selected = -1;
        for (int i = 0; i < rows.size(); ++i)
            if (rows.at(i).type == Row::Route && isCurrent(rows.at(i).route)) {
                selected = i;
                break;
            }
        ensureVisible(selected);
        viewport()->update();
    }
    void clearSelection()
    {
        selected = -1;
        viewport()->update();
    }
    void move(int delta)
    {
        int i = selected;
        const int step = delta > 0 ? 1 : -1;
        int left = qAbs(delta);
        if (i < 0)
            i = step > 0 ? -1 : int(rows.size());
        int last = selected;
        while (left > 0) {
            i += step;
            if (i < 0 || i >= rows.size())
                break;
            if (rows.at(i).type == Row::Route) {
                last = i;
                --left;
            }
        }
        if (last >= 0) {
            selected = last;
            ensureVisible(selected);
            viewport()->update();
        }
    }

signals:
    void activated(const WebRoute &route);
    void fileRequested(const QString &file, int line);

protected:
    void paintEvent(QPaintEvent *) override
    {
        QPainter p(viewport());
        p.setRenderHint(QPainter::Antialiasing);
        const int y0 = -verticalScrollBar()->value();
        const int w = viewport()->width();
        int y = y0;
        for (int i = 0; i < rows.size(); ++i) {
            const int h = heightOf(rows.at(i));
            if (y + h >= 0 && y <= viewport()->height())
                paintRow(p, rows.at(i), QRect(0, y, w, h), i);
            y += h;
        }
    }
    void resizeEvent(QResizeEvent *e) override
    {
        QAbstractScrollArea::resizeEvent(e);
        updateScroll();
    }
    void mouseMoveEvent(QMouseEvent *e) override
    {
        const int i = rowAt(e->position().toPoint().y());
        const int h = i >= 0 && rows.at(i).type == Row::Route ? i : -1;
        const bool inFile = h >= 0 && fileZone(rowRect(h)).contains(e->position().toPoint());
        if (h != hover || inFile != hoverFile) {
            hover = h;
            hoverFile = inFile;
            if (h >= 0)
                selected = h;
            viewport()->setCursor(h >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
            viewport()->update();
        }
    }
    void leaveEvent(QEvent *) override
    {
        hover = -1;
        viewport()->update();
    }
    void mouseReleaseEvent(QMouseEvent *e) override
    {
        if (e->button() != Qt::LeftButton)
            return;
        const int i = rowAt(e->position().toPoint().y());
        if (i < 0 || rows.at(i).type != Row::Route)
            return;
        const WebRoute r = rows.at(i).route;
        if (fileZone(rowRect(i)).contains(e->position().toPoint()) || (e->modifiers() & Qt::ControlModifier))
            emit fileRequested(r.file, r.line);
        else
            emit activated(r);
    }
    bool viewportEvent(QEvent *e) override
    {
        if (e->type() == QEvent::ToolTip) {
            auto *he = static_cast<QHelpEvent *>(e);
            const int i = rowAt(he->pos().y());
            if (i >= 0 && rows.at(i).type == Row::Route) {
                const WebRoute &r = rows.at(i).route;
                QString tip = r.file + (r.line > 0 ? QStringLiteral(":%1").arg(r.line) : QString());
                if (!r.groups.isEmpty())
                    tip += QLatin1Char('\n') + tr("In %1 (not part of the URL)").arg(r.groups.join(QStringLiteral(", ")));
                const QList<WebRoutes::Param> ps = WebRoutes::params(r.path);
                if (!ps.isEmpty()) {
                    QStringList names;
                    for (const WebRoutes::Param &pa : ps)
                        names << pa.name;
                    tip += QLatin1Char('\n') + tr("Asks for: %1").arg(names.join(QStringLiteral(", ")));
                }
                tip += QLatin1Char('\n') + tr("Ctrl+click or the file button opens the file");
                QToolTip::showText(he->globalPos(), tip, viewport());
            } else {
                QToolTip::hideText();
            }
            return true;
        }
        return QAbstractScrollArea::viewportEvent(e);
    }

private:
    QList<Row> rows;
    int total = 0, selected = -1, hover = -1;
    bool hoverFile = false;

    bool isCurrent(const WebRoute &r) const
    {
        return !current.isEmpty() && r.kind == WebRoute::Kind::Page && WebRoutes::regex(r.path).match(current).hasMatch();
    }
    int heightOf(const Row &r) const
    {
        const int fh = fontMetrics().height();
        switch (r.type) {
        case Row::Header: return fh + 14;
        case Row::Sub: return fh + 8;
        case Row::Route: return fh + 12;
        default: return fh + 6;
        }
    }
    void finish()
    {
        total = 6;
        for (const Row &r : std::as_const(rows))
            total += heightOf(r);
        selected = -1;
        hover = -1;
        updateScroll();
        verticalScrollBar()->setValue(0);
        viewport()->update();
    }
    void updateScroll()
    {
        verticalScrollBar()->setRange(0, qMax(0, total - viewport()->height()));
        verticalScrollBar()->setPageStep(viewport()->height());
        verticalScrollBar()->setSingleStep(fontMetrics().height() + 12);
    }
    QRect rowRect(int index) const
    {
        int y = -verticalScrollBar()->value();
        for (int i = 0; i < index; ++i)
            y += heightOf(rows.at(i));
        return QRect(0, y, viewport()->width(), index >= 0 && index < rows.size() ? heightOf(rows.at(index)) : 0);
    }
    int rowAt(int y) const
    {
        int top = -verticalScrollBar()->value();
        for (int i = 0; i < rows.size(); ++i) {
            const int h = heightOf(rows.at(i));
            if (y >= top && y < top + h)
                return i;
            top += h;
        }
        return -1;
    }
    QRect fileZone(const QRect &r) const { return QRect(r.right() - 30, r.top() + 2, 26, r.height() - 4); }
    void ensureVisible(int index)
    {
        if (index < 0)
            return;
        int top = 0;
        for (int i = 0; i < index; ++i)
            top += heightOf(rows.at(i));
        const int h = heightOf(rows.at(index));
        QScrollBar *sb = verticalScrollBar();
        if (top < sb->value())
            sb->setValue(top - (index > 0 && rows.at(index - 1).type != Row::Route ? heightOf(rows.at(index - 1)) : 0));
        else if (top + h > sb->value() + viewport()->height())
            sb->setValue(top + h - viewport()->height());
    }

    void paintRow(QPainter &p, const Row &row, const QRect &r, int index)
    {
        const Theme &t = theme;
        const QFontMetrics fm(font(), viewport());
        const qreal dpr = devicePixelRatioF();
        if (row.type == Row::Header) {
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() * 0.82);
            f.setBold(true);
            f.setLetterSpacing(QFont::PercentageSpacing, 106);
            p.setFont(f);
            const QFontMetrics hm(f, viewport());
            const QRect text = r.adjusted(14, 6, -14, 0);
            if (index > 0) {
                p.setPen(t.border);
                p.drawLine(r.left() + 10, r.top() + 1, r.right() - 10, r.top() + 1);
            }
            QFont plain = f;
            plain.setBold(false);
            plain.setLetterSpacing(QFont::PercentageSpacing, 100);
            const QFontMetrics pm(plain, viewport());
            const int rightW = row.right.isEmpty() ? 0 : pm.horizontalAdvance(row.right) + 12;
            // "NEXT.JS APP ROUTER  src/app": the router in small capitals, where it reads from as written.
            const QString source = hm.elidedText(row.left.toUpper(), Qt::ElideRight, text.width() - rightW);
            p.setPen(t.editorFg);
            p.drawText(text, Qt::AlignLeft | Qt::AlignVCenter, source);
            const int sourceW = hm.horizontalAdvance(source) + 10;
            p.setFont(plain);
            p.setPen(t.textMuted);
            if (!row.extra.isEmpty() && sourceW < text.width() - rightW)
                p.drawText(text.adjusted(sourceW, 0, -rightW, 0), Qt::AlignLeft | Qt::AlignVCenter,
                           pm.elidedText(row.extra, Qt::ElideMiddle, text.width() - rightW - sourceW));
            p.drawText(text, Qt::AlignRight | Qt::AlignVCenter, row.right);
            p.setFont(font());
            return;
        }
        if (row.type == Row::Sub) {
            QFont f = font();
            f.setPointSizeF(f.pointSizeF() * 0.82);
            p.setFont(f);
            p.setPen(t.textMuted);
            p.drawText(r.adjusted(14, 2, -14, 0), Qt::AlignLeft | Qt::AlignVCenter, row.left);
            p.setFont(font());
            return;
        }
        if (row.type == Row::Message) {
            p.setPen(t.textMuted);
            p.drawText(r.adjusted(14, 0, -14, 0), Qt::AlignLeft | Qt::AlignVCenter, fm.elidedText(row.left, Qt::ElideRight, r.width() - 28));
            return;
        }

        const WebRoute &route = row.route;
        const bool sel = index == selected;
        const bool cur = isCurrent(route);
        if (sel) {
            QPainterPath bg;
            bg.addRoundedRect(QRectF(r.adjusted(6, 1, -6, -1)), 6, 6);
            p.fillPath(bg, t.selection);
        }
        // Marker: the open page gets an accent dot, the others their kind's icon.
        const int cy = r.center().y();
        if (cur) {
            p.setPen(Qt::NoPen);
            p.setBrush(t.accent);
            p.drawEllipse(QPointF(20, cy + 0.5), 3.5, 3.5);
            p.setBrush(Qt::NoBrush);
        } else {
            const QPixmap icon = Icons::pixmap(kindIcon(route.kind), t.textMuted, 14, dpr);
            p.drawPixmap(13, cy - 7, icon);
        }

        // The file on the right, then the path in what is left.
        const int fileBtn = sel ? 30 : 0;
        const QString file = route.file + (route.line > 0 ? QStringLiteral(":%1").arg(route.line) : QString());
        QFont small = font();
        small.setPointSizeF(small.pointSizeF() * 0.88);
        const QFontMetrics sm(small, viewport());
        const int left = 34;
        const int pathW = pathWidth(route.path, fm);
        const int avail = r.width() - left - 14 - fileBtn;
        const int fileW = qMin(sm.horizontalAdvance(file) + 2, qMax(avail - pathW - 24, avail * 2 / 5));
        if (fileW > 20) {
            p.setFont(small);
            p.setPen(t.textMuted);
            p.drawText(QRect(r.right() - 14 - fileBtn - fileW, r.top(), fileW, r.height()), Qt::AlignRight | Qt::AlignVCenter,
                       sm.elidedText(file, Qt::ElideMiddle, fileW));
            p.setFont(font());
        }
        if (sel) {
            const QRect z = fileZone(r);
            if (hoverFile && index == hover) {
                QPainterPath bg;
                bg.addRoundedRect(QRectF(z), 5, 5);
                p.fillPath(bg, t.currentLine);
            }
            p.drawPixmap(z.center().x() - 7, z.center().y() - 7, Icons::pixmap(QStringLiteral(":/new-icons/file-code.svg"), t.editorFg, 14, dpr));
        }
        p.save();
        p.setClipRect(QRect(left, r.top(), qMax(0, avail - (fileW > 20 ? fileW + 16 : 0)), r.height()));
        drawPath(p, route.path, row.shared, QPoint(left, r.top()), r.height(), fm, cur);
        p.restore();
    }

    int pathWidth(const QString &path, const QFontMetrics &fm) const
    {
        int w = 0;
        const QStringList segs = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (segs.isEmpty())
            return fm.horizontalAdvance(QLatin1Char('/'));
        for (const QString &s : segs) {
            w += fm.horizontalAdvance(QLatin1Char('/')) + 1;
            int last = 0;
            auto it = tokenRe().globalMatch(s);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                w += fm.horizontalAdvance(s.mid(last, m.capturedStart() - last));
                const QList<WebRoutes::Param> ps = WebRoutes::params(m.captured());
                w += fm.horizontalAdvance(ps.isEmpty() ? m.captured() : chipText(ps.first())) + 14;
                last = int(m.capturedEnd());
            }
            w += fm.horizontalAdvance(s.mid(last));
        }
        return w;
    }

    // "/blog/[slug]": the slashes muted, the segments shared with the row above dimmer, params as chips.
    void drawPath(QPainter &p, const QString &path, int shared, QPoint at, int h, const QFontMetrics &fm, bool current)
    {
        const Theme &t = theme;
        int x = at.x();
        const int base = at.y() + (h - fm.height()) / 2;
        auto text = [&](const QString &s, const QColor &c) {
            p.setPen(c);
            p.drawText(QRect(x, at.y(), fm.horizontalAdvance(s) + 1, h), Qt::AlignLeft | Qt::AlignVCenter, s);
            x += fm.horizontalAdvance(s);
        };
        const QColor strong = current ? t.accent : t.editorFg;
        const QStringList segs = path.split(QLatin1Char('/'), Qt::SkipEmptyParts);
        if (segs.isEmpty()) {
            text(QStringLiteral("/"), strong);
            return;
        }
        for (int i = 0; i < segs.size(); ++i) {
            const bool dim = i < shared;
            text(QStringLiteral("/"), t.textMuted);
            x += 1;
            const QString &s = segs.at(i);
            int last = 0;
            auto it = tokenRe().globalMatch(s);
            while (it.hasNext()) {
                const QRegularExpressionMatch m = it.next();
                text(s.mid(last, m.capturedStart() - last), dim ? t.textMuted : strong);
                const QList<WebRoutes::Param> ps = WebRoutes::params(m.captured());
                const QString label = ps.isEmpty() ? m.captured() : chipText(ps.first());
                const int cw = fm.horizontalAdvance(label) + 12;
                const QRectF chip(x + 1, base + 1, cw, fm.height() - 2);
                QColor fill = t.accent;
                fill.setAlphaF(dim ? 0.08 : 0.16);
                QColor edge = t.accent;
                edge.setAlphaF(dim ? 0.25 : 0.55);
                QPainterPath pp;
                pp.addRoundedRect(chip, chip.height() / 2, chip.height() / 2);
                p.fillPath(pp, fill);
                p.setPen(QPen(edge, 1));
                p.drawPath(pp);
                p.setPen(dim ? t.textMuted : t.editorFg);
                p.drawText(chip, Qt::AlignCenter, label);
                x += cw + 2;
                last = int(m.capturedEnd());
            }
            text(s.mid(last), dim ? t.textMuted : strong);
        }
        if (path.endsWith(QLatin1Char('/')) && path.size() > 1)
            text(QStringLiteral("/"), t.textMuted);
    }
};

RoutePopup::RoutePopup(QLineEdit *address, QWidget *parent) : QFrame(parent, Qt::Popup | Qt::FramelessWindowHint), m_address(address)
{
    setObjectName(QStringLiteral("routePopup"));
    setFocusPolicy(Qt::StrongFocus);
    setAttribute(Qt::WA_WindowPropagation);
    m_pages = new QStackedWidget(this);

    auto *listPage = new QWidget(this);
    auto *ll = new QVBoxLayout(listPage);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->setSpacing(0);
    m_list = new RouteList(listPage);
    m_footer = new QLabel(listPage);
    m_footer->setObjectName(QStringLiteral("routeFooter"));
    m_footer->setWordWrap(true);
    m_footer->setContentsMargins(14, 6, 14, 7);
    ll->addWidget(m_list, 1);
    ll->addWidget(m_footer);
    m_pages->addWidget(listPage);

    m_form = new QWidget(this);
    auto *fl = new QVBoxLayout(m_form);
    fl->setContentsMargins(16, 14, 16, 12);
    fl->setSpacing(10);
    m_formTitle = new QLabel(m_form);
    m_formTitle->setTextFormat(Qt::RichText);
    m_formTitle->setWordWrap(true);
    m_fields = new QWidget(m_form);
    m_formPreview = new QLabel(m_form);
    m_formPreview->setObjectName(QStringLiteral("routeMuted"));
    m_formPreview->setWordWrap(true);
    m_backBtn = new QPushButton(tr("Back"), m_form);
    m_openBtn = new QPushButton(tr("Open"), m_form);
    m_openBtn->setDefault(true);
    m_backBtn->setAutoDefault(false);
    auto *buttons = new QHBoxLayout;
    buttons->addWidget(m_backBtn);
    buttons->addStretch(1);
    buttons->addWidget(m_openBtn);
    fl->addWidget(m_formTitle);
    fl->addWidget(m_fields);
    fl->addWidget(m_formPreview);
    fl->addLayout(buttons);
    m_pages->addWidget(m_form);

    auto *outer = new QVBoxLayout(this);
    outer->setContentsMargins(1, 1, 1, 1);
    outer->addWidget(m_pages);

    connect(m_list, &RouteList::activated, this, &RoutePopup::activate);
    connect(m_list, &RouteList::fileRequested, this, [this](const QString &file, int line) {
        hide();
        emit fileRequested(file, line);
    });
    connect(m_address, &QLineEdit::textEdited, this, [this](const QString &text) {
        if (isVisible() && m_pages->currentWidget() != m_form)
            setFilter(text);
    });
    connect(m_openBtn, &QPushButton::clicked, this, &RoutePopup::submitForm);
    connect(m_backBtn, &QPushButton::clicked, this, &RoutePopup::backToList);
}

void RoutePopup::setSets(const QList<WebRouteSet> &sets)
{
    m_list->sets = sets;
    m_list->rebuild();
}

void RoutePopup::setCurrentPath(const QString &path)
{
    m_list->current = path;
    m_list->viewport()->update();
}

void RoutePopup::setNote(const QString &note)
{
    m_note = note;
}

void RoutePopup::setFilter(const QString &text)
{
    // "http://localhost:3000/blog" filters by "/blog"; repeated slashes count as one.
    QString f = text.trimmed();
    const int scheme = int(f.indexOf(QLatin1String("://")));
    if (scheme >= 0) {
        const int slash = int(f.indexOf(QLatin1Char('/'), scheme + 3));
        f = slash < 0 ? QString() : f.mid(slash);
    }
    static const QRegularExpression slashes(QStringLiteral("/{2,}"));
    f.replace(slashes, QStringLiteral("/"));
    if (f == QLatin1String("/"))
        f.clear();
    m_replaceOnType = false; // the user is typing an address already
    m_list->filter = f;
    m_list->rebuild();
    if (f.isEmpty())
        m_list->selectCurrent();
    if (isVisible())
        place();
}

void RoutePopup::restyle(const Theme &t)
{
    m_list->theme = t;
    setStyleSheet(QStringLiteral("QFrame#routePopup { background: %1; border: 1px solid %2; }"
                                 "QFrame#routePopup QLabel { background: transparent; }"
                                 "QLabel#routeFooter { color: %3; border-top: 1px solid %2; }"
                                 "QLabel#routeMuted { color: %3; }")
                      .arg(t.panel.name(), t.border.name(), t.textMuted.name()));
    QPalette pal = m_list->viewport()->palette();
    pal.setColor(QPalette::Base, t.panel);
    m_list->viewport()->setPalette(pal);
    m_list->viewport()->update();
}

void RoutePopup::open()
{
    m_formOnly = false;
    m_replaceOnType = true;
    m_pages->setCurrentIndex(0);
    m_list->filter.clear();
    m_list->rebuild();
    m_list->selectCurrent();
    QStringList hints{tr("↑ ↓ to choose, Enter to open, Ctrl+click to open the file")};
    if (!m_note.isEmpty())
        hints << m_note;
    m_footer->setText(hints.join(QLatin1Char('\n')));
    place();
    show();
    raise();
    setFocus();
}

void RoutePopup::openRoute(const WebRoute &route)
{
    m_formOnly = true;
    place();
    show();
    showForm(route);
}

bool RoutePopup::recentlyClosed() const
{
    return m_closed.isValid() && m_closed.elapsed() < 250;
}

bool RoutePopup::hasSelection() const
{
    return m_list->selectedRoute();
}

void RoutePopup::place()
{
    const QRect screen = m_address->screen()->availableGeometry();
    const int width = qMin(qMax(m_address->width() + 60, 460), screen.width() - 16);
    int height;
    if (m_pages->currentWidget() == m_form) {
        height = m_form->sizeHint().height() + 2;
    } else {
        const int footer = m_footer->heightForWidth(width - 2);
        height = qMin(m_list->contentHeight(), kMaxListHeight) + (footer > 0 ? footer : m_footer->sizeHint().height()) + 2;
    }
    QPoint at = m_address->mapToGlobal(QPoint(-30, m_address->height() + 3));
    if (at.x() + width > screen.right() - 8)
        at.setX(screen.right() - 8 - width);
    at.setX(qMax(screen.left() + 8, at.x()));
    if (at.y() + height > screen.bottom() - 8) {
        const QPoint above = m_address->mapToGlobal(QPoint(0, -3 - height));
        if (above.y() >= screen.top())
            at.setY(above.y());
        else
            height = screen.bottom() - 8 - at.y();
    }
    setGeometry(at.x(), at.y(), width, height);
}

void RoutePopup::activate(const WebRoute &route)
{
    if (WebRoutes::params(route.path).isEmpty()) {
        hide();
        emit routeChosen(route.path);
        return;
    }
    showForm(route);
}

void RoutePopup::showForm(const WebRoute &route)
{
    m_formRoute = route;
    delete m_fields->layout();
    qDeleteAll(m_fields->findChildren<QWidget *>(QString(), Qt::FindDirectChildrenOnly));
    m_edits.clear();
    auto *grid = new QGridLayout(m_fields);
    grid->setContentsMargins(0, 0, 0, 0);
    grid->setHorizontalSpacing(10);
    grid->setVerticalSpacing(6);
    const QList<WebRoutes::Param> ps = WebRoutes::params(route.path);
    int row = 0;
    for (const WebRoutes::Param &p : ps) {
        auto *name = new QLabel(QStringLiteral("<b>%1</b>").arg(p.name.toHtmlEscaped()), m_fields);
        auto *edit = new QLineEdit(m_fields);
        edit->setText(m_values.value(p.name));
        edit->setPlaceholderText(p.rest ? (p.optional ? tr("a/b/c, or empty") : tr("a/b/c")) : (p.optional ? tr("optional") : tr("value")));
        auto *hint = new QLabel(p.rest ? (p.optional ? tr("any number of segments, or none") : tr("one or more segments")) : (p.optional ? tr("optional") : tr("required")),
                                m_fields);
        hint->setObjectName(QStringLiteral("routeMuted"));
        grid->addWidget(name, row, 0);
        grid->addWidget(edit, row, 1);
        grid->addWidget(hint, row, 2);
        connect(edit, &QLineEdit::textChanged, this, &RoutePopup::updateFormPreview);
        connect(edit, &QLineEdit::returnPressed, this, &RoutePopup::submitForm);
        m_edits.append({p, edit});
        ++row;
    }
    grid->setColumnStretch(1, 1);
    // The route with its parameters in bold.
    QString title = route.path.toHtmlEscaped();
    title.replace(QRegularExpression(QStringLiteral(R"((\[\[?(?:\.\.\.)?[^\[\]]+\]\]?))")), QStringLiteral("<b>\\1</b>"));
    m_formTitle->setText(tr("Open %1").arg(title) + QStringLiteral("<br><span style=\"font-size: small\">%1</span>").arg(route.file.toHtmlEscaped()));
    m_backBtn->setText(m_formOnly ? tr("Cancel") : tr("Back"));
    m_pages->setCurrentWidget(m_form);
    updateFormPreview();
    place();
    if (!m_edits.isEmpty()) {
        m_edits.first().second->setFocus();
        m_edits.first().second->selectAll();
    }
}

void RoutePopup::updateFormPreview()
{
    QHash<QString, QString> values;
    for (const auto &[p, edit] : std::as_const(m_edits))
        values.insert(p.name, edit->text());
    const QString url = WebRoutes::fill(m_formRoute.path, values);
    m_openBtn->setEnabled(!url.isEmpty());
    m_formPreview->setText(url.isEmpty() ? tr("Fill in the required values.") : tr("Opens %1").arg(url));
}

void RoutePopup::submitForm()
{
    QHash<QString, QString> values;
    for (const auto &[p, edit] : std::as_const(m_edits))
        values.insert(p.name, edit->text().trimmed());
    const QString url = WebRoutes::fill(m_formRoute.path, values);
    if (url.isEmpty())
        return;
    for (auto it = values.cbegin(); it != values.cend(); ++it)
        m_values.insert(it.key(), it.value());
    hide();
    emit routeChosen(url);
}

void RoutePopup::backToList()
{
    if (m_formOnly) {
        hide();
        return;
    }
    m_pages->setCurrentIndex(0);
    place();
    setFocus();
}

void RoutePopup::keyPressEvent(QKeyEvent *e)
{
    if (m_pages->currentWidget() == m_form) {
        if (e->key() == Qt::Key_Escape)
            backToList();
        else
            QFrame::keyPressEvent(e);
        return;
    }
    switch (e->key()) {
    case Qt::Key_Escape:
        hide();
        return;
    case Qt::Key_Up: m_list->move(-1); return;
    case Qt::Key_Down: m_list->move(1); return;
    case Qt::Key_PageUp: m_list->move(-8); return;
    case Qt::Key_PageDown: m_list->move(8); return;
    case Qt::Key_Return:
    case Qt::Key_Enter:
        if (const RouteList::Row *row = m_list->selectedRoute()) {
            activate(row->route);
            return;
        }
        hide();
        QApplication::sendEvent(m_address, e); // the typed text, as an address
        return;
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        hide();
        return;
    default:
        // Everything else edits the address bar, which filters the list. The first character typed replaces the
        // address shown, as in a browser; moving the cursor first keeps it.
        if (m_replaceOnType) {
            const QString typed = e->text();
            if ((!typed.isEmpty() && typed.at(0).isPrint()) || e->key() == Qt::Key_Backspace || e->key() == Qt::Key_Delete)
                m_address->selectAll();
            m_replaceOnType = false;
        }
        QApplication::sendEvent(m_address, e);
        return;
    }
}

bool RoutePopup::event(QEvent *e)
{
    if (e->type() == QEvent::InputMethod && m_pages->currentWidget() != m_form) {
        QApplication::sendEvent(m_address, e);
        return true;
    }
    return QFrame::event(e);
}

void RoutePopup::hideEvent(QHideEvent *e)
{
    m_closed.start();
    QFrame::hideEvent(e);
}

#include "RoutePopup.moc"
