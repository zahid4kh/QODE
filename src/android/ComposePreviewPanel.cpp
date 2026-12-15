#include "android/ComposePreviewPanel.h"

#include "settings/Icons.h"
#include "settings/SettingsManager.h"
#include "settings/Theme.h"
#include "window/ElidedLabel.h"

#include <QComboBox>
#include <QFileInfo>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QLocale>
#include <QMouseEvent>
#include <QPainter>
#include <QProgressBar>
#include <QPushButton>
#include <QScrollArea>
#include <QSet>
#include <QSignalBlocker>
#include <QToolButton>
#include <QToolTip>
#include <QUrl>
#include <QVBoxLayout>

namespace {

Theme currentTheme()
{
    return Theme::byName(SettingsManager::instance().theme());
}

} // namespace

// --- PreviewImage --------------------------------------------------------------------------------------------------------

PreviewImage::PreviewImage(QWidget *parent)
    : QWidget(parent)
{
    setMouseTracking(true);
    setSizePolicy(QSizePolicy::Preferred, QSizePolicy::Preferred);
}

void PreviewImage::setImage(const QPixmap &image, int dpi, const QList<PreviewRenderer::View> &views)
{
    m_image = image;
    m_dpi = qMax(1, dpi);
    m_views = views;
    m_hover = -1;
    m_stale = false;
    updateGeometry();
    update();
}

void PreviewImage::setZoom(double zoom)
{
    m_zoom = zoom;
    updateGeometry();
    update();
}

void PreviewImage::setFitHeight(int height)
{
    if (height == m_fitHeight)
        return;
    m_fitHeight = height;
    updateGeometry();
    update();
}

void PreviewImage::setStale(bool stale)
{
    m_stale = stale;
    update();
}

QSize PreviewImage::shownSize(int width) const
{
    if (m_image.isNull())
        return {qMax(0, width), 0};
    // Natural size: one dp per logical pixel.
    const double natural = m_image.width() * 160.0 / m_dpi;
    double w = m_zoom > 0 ? natural * m_zoom : qMin<double>(natural, width);
    if (m_zoom <= 0 && m_fitHeight > 0) // the whole preview in view: a phone screen is much taller than the panel is wide
        w = qMin<double>(w, double(m_fitHeight) * m_image.width() / qMax(1, m_image.height()));
    if (m_zoom <= 0 && w < 1)
        w = natural;
    const double h = w * m_image.height() / qMax(1, m_image.width());
    return {qMax(1, qRound(w)), qMax(1, qRound(h))};
}

int PreviewImage::heightForWidth(int width) const
{
    return shownSize(width).height();
}

QSize PreviewImage::sizeHint() const
{
    if (m_image.isNull())
        return {100, 0};
    // Asks for no width of its own when fitting (an island panel must not widen the window).
    const QSize s = shownSize(m_zoom > 0 ? 0 : 100);
    return {m_zoom > 0 ? s.width() : 100, s.height()};
}

QString PreviewImage::pathOf(const QString &fileName) const
{
    if (!m_resolver)
        return {};
    auto it = m_paths.constFind(fileName);
    if (it == m_paths.constEnd())
        it = m_paths.insert(fileName, m_resolver(fileName));
    return it.value();
}

int PreviewImage::viewAt(const QPoint &pos) const
{
    if (m_image.isNull())
        return -1;
    const QSize s = shownSize(width());
    if (pos.x() >= s.width() || pos.y() >= s.height())
        return -1;
    const double scale = double(m_image.width()) / s.width();
    const QPoint p(qRound(pos.x() * scale), qRound(pos.y() * scale));
    // The innermost box of the project's code (library composables, Box / Column in Material, are not where to go).
    int best = -1;
    for (int i = 0; i < m_views.size(); ++i) {
        const PreviewRenderer::View &v = m_views.at(i);
        if (!v.rect.contains(p) || pathOf(v.file).isEmpty())
            continue;
        if (best < 0 || v.depth > m_views.at(best).depth
            || (v.depth == m_views.at(best).depth && qint64(v.rect.width()) * v.rect.height()
                                                         < qint64(m_views.at(best).rect.width()) * m_views.at(best).rect.height()))
            best = i;
    }
    return best;
}

void PreviewImage::paintEvent(QPaintEvent *)
{
    QPainter p(this);
    if (m_image.isNull())
        return;
    const Theme t = currentTheme();
    const QSize s = shownSize(width());
    const QRect target(QPoint(0, 0), s);
    // A checkerboard shows what the preview leaves transparent (no showBackground).
    const int cell = 8;
    QColor a = t.panel, b = t.panel.lightness() > 128 ? t.panel.darker(108) : t.panel.lighter(130);
    p.save();
    p.setClipRect(target);
    for (int y = 0; y < s.height(); y += cell)
        for (int x = 0; x < s.width(); x += cell)
            p.fillRect(x, y, cell, cell, ((x / cell + y / cell) % 2) ? a : b);
    p.restore();
    p.setRenderHint(QPainter::SmoothPixmapTransform);
    p.drawPixmap(target, m_image);
    if (m_stale)
        p.fillRect(target, QColor(t.panel.red(), t.panel.green(), t.panel.blue(), 140));
    p.setPen(t.border);
    p.drawRect(target.adjusted(0, 0, -1, -1));
    if (m_hover >= 0 && m_hover < m_views.size()) {
        const double scale = double(s.width()) / m_image.width();
        const QRect r = m_views.at(m_hover).rect;
        const QRectF box(r.x() * scale, r.y() * scale, r.width() * scale, r.height() * scale);
        QPen pen(t.accent);
        pen.setWidthF(1.5);
        p.setPen(pen);
        p.setBrush(Qt::NoBrush);
        p.drawRect(box.adjusted(0.75, 0.75, -0.75, -0.75));
    }
}

void PreviewImage::mouseMoveEvent(QMouseEvent *event)
{
    const int v = viewAt(event->position().toPoint());
    if (v != m_hover) {
        m_hover = v;
        setCursor(v >= 0 ? Qt::PointingHandCursor : Qt::ArrowCursor);
        update();
        if (v >= 0)
            QToolTip::showText(event->globalPosition().toPoint(),
                               tr("%1:%2 — click to open").arg(m_views.at(v).file).arg(m_views.at(v).line), this);
        else
            QToolTip::hideText();
    }
}

void PreviewImage::mousePressEvent(QMouseEvent *event)
{
    if (event->button() != Qt::LeftButton)
        return;
    const int v = viewAt(event->position().toPoint());
    if (v >= 0)
        emit sourceRequested(pathOf(m_views.at(v).file), m_views.at(v).line);
}

void PreviewImage::leaveEvent(QEvent *)
{
    if (m_hover >= 0) {
        m_hover = -1;
        update();
    }
}

// --- ComposePreviewPanel -------------------------------------------------------------------------------------------------

ComposePreviewPanel::ComposePreviewPanel(QWidget *parent)
    : QWidget(parent)
{
    auto *v = new QVBoxLayout(this);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(0);

    auto *head = new QWidget(this);
    auto *hl = new QHBoxLayout(head);
    hl->setContentsMargins(8, 4, 4, 2);
    hl->setSpacing(2);
    m_title = new ElidedLabel(this, Qt::ElideRight);
    QFont bold = m_title->font();
    bold.setBold(true);
    m_title->setFont(bold);
    m_title->setFullText(tr("Compose Preview"));
    hl->addWidget(m_title, 1);
    m_zoom = new QComboBox(this);
    m_zoom->addItem(tr("Fit"), 0.0);
    m_zoom->addItem(QStringLiteral("50%"), 0.5);
    m_zoom->addItem(QStringLiteral("75%"), 0.75);
    m_zoom->addItem(QStringLiteral("100%"), 1.0);
    m_zoom->addItem(QStringLiteral("150%"), 1.5);
    m_zoom->setToolTip(tr("Zoom (100%: one dp per pixel; Fit: each preview whole in the panel, at most 100%)"));
    m_zoom->setMinimumContentsLength(4);
    hl->addWidget(m_zoom);
    m_refresh = new QToolButton(this);
    m_refresh->setAutoRaise(true);
    m_refresh->setToolTip(tr("Build and draw the previews again"));
    Icons::bind(m_refresh, QStringLiteral(":/new-icons/refresh-cw.svg"));
    hl->addWidget(m_refresh);
    m_close = new QToolButton(this);
    m_close->setAutoRaise(true);
    m_close->setToolTip(tr("Close"));
    Icons::bind(m_close, QStringLiteral(":/new-icons/x.svg"));
    hl->addWidget(m_close);
    v->addWidget(head);

    auto *opts = new QWidget(this);
    auto *ol = new QHBoxLayout(opts);
    ol->setContentsMargins(8, 0, 4, 4);
    ol->setSpacing(4);
    m_scope = new QComboBox(this);
    m_scope->addItem(tr("This file"));
    m_scope->addItem(tr("Whole module"));
    m_scope->setToolTip(tr("The previews of the Kotlin file in the editor, or every preview of its module in a grid"));
    m_scope->setMinimumContentsLength(6);
    m_scope->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    ol->addWidget(m_scope);
    auto toggle = [this, ol](const QString &text, const QString &tip) {
        auto *b = new QToolButton(this);
        b->setText(text);
        b->setCheckable(true);
        b->setAutoRaise(true);
        b->setToolButtonStyle(Qt::ToolButtonTextOnly);
        b->setToolTip(tip);
        ol->addWidget(b);
        return b;
    };
    m_dark = toggle(tr("Dark"), tr("Also draw each preview in dark mode (night uiMode)"));
    m_largeFont = toggle(QStringLiteral("150%"), tr("Also draw each preview with the font scale at 150%"));
    ol->addStretch(1);
    v->addWidget(opts);

    m_status = new ElidedLabel(this, Qt::ElideRight);
    m_status->setContentsMargins(8, 0, 8, 4);
    v->addWidget(m_status);

    m_notice = new QFrame(this);
    m_notice->setObjectName(QStringLiteral("previewNotice"));
    auto *nl = new QVBoxLayout(m_notice);
    nl->setContentsMargins(10, 8, 10, 8);
    nl->setSpacing(6);
    m_noticeText = new QLabel(m_notice);
    m_noticeText->setWordWrap(true);
    m_noticeText->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_noticeText->setTextFormat(Qt::RichText);
    nl->addWidget(m_noticeText);
    m_progress = new QProgressBar(m_notice);
    m_progress->setTextVisible(false);
    m_progress->setMaximumHeight(6);
    m_progress->hide();
    nl->addWidget(m_progress);
    m_noticeButton = new QPushButton(m_notice);
    m_noticeButton->hide();
    auto *bl = new QHBoxLayout;
    bl->addWidget(m_noticeButton);
    bl->addStretch(1);
    nl->addLayout(bl);
    m_notice->hide();
    auto *noticeWrap = new QWidget(this);
    auto *nw = new QVBoxLayout(noticeWrap);
    nw->setContentsMargins(8, 2, 8, 6);
    nw->addWidget(m_notice);
    v->addWidget(noticeWrap);

    m_scroll = new QScrollArea(this);
    m_scroll->setWidgetResizable(true);
    m_scroll->setFrameShape(QFrame::NoFrame);
    m_scroll->setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff); // Fit; a zoom shows it
    m_cardsHost = new QWidget(m_scroll);
    m_cards = new QGridLayout(m_cardsHost);
    m_cards->setContentsMargins(8, 4, 8, 8);
    m_cards->setHorizontalSpacing(10);
    m_cards->setVerticalSpacing(12);
    m_empty = new QLabel(m_cardsHost);
    m_empty->setWordWrap(true);
    m_empty->setAlignment(Qt::AlignHCenter | Qt::AlignTop);
    m_empty->setContentsMargins(12, 24, 12, 12);
    m_empty->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    m_scroll->setWidget(m_cardsHost);
    v->addWidget(m_scroll, 1);

    connect(m_close, &QToolButton::clicked, this, &ComposePreviewPanel::closeRequested);
    connect(m_refresh, &QToolButton::clicked, this, &ComposePreviewPanel::refreshRequested);
    connect(m_noticeButton, &QPushButton::clicked, this, &ComposePreviewPanel::noticeActionRequested);
    connect(m_zoom, &QComboBox::currentIndexChanged, this, &ComposePreviewPanel::applyZoom);
    auto options = [this] { emit optionsChanged(gallery(), m_dark->isChecked(), m_largeFont->isChecked()); };
    connect(m_scope, &QComboBox::currentIndexChanged, this, [this, options] {
        relayout();
        options();
    });
    connect(m_dark, &QToolButton::toggled, this, options);
    connect(m_largeFont, &QToolButton::toggled, this, options);
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this, &ComposePreviewPanel::updateColors);
    updateColors();
    setEmptyText(tr("Open a Kotlin file with @Preview functions."));
    relayout();
}

void ComposePreviewPanel::setOptions(bool gallery, bool dark, bool largeFont)
{
    const QSignalBlocker b1(m_scope), b2(m_dark), b3(m_largeFont);
    m_scope->setCurrentIndex(gallery ? 1 : 0);
    m_dark->setChecked(dark);
    m_largeFont->setChecked(largeFont);
    relayout();
}

bool ComposePreviewPanel::gallery() const
{
    return m_scope->currentIndex() == 1;
}

int ComposePreviewPanel::columns() const
{
    if (!gallery())
        return 1;
    return qBound(1, (m_scroll->viewport()->width() - 16) / 230, 6); // cards about 230 px wide at least
}

int ComposePreviewPanel::fitHeight() const
{
    const int h = qMax(120, m_scroll->viewport()->height() - 56); // room for the card's title
    return gallery() ? qMin(h, 360) : h;
}

// The cards in m_order: one column for a file, a grid under a heading per file for the module.
void ComposePreviewPanel::relayout()
{
    while (m_cards->count() > 0)
        m_cards->takeAt(0); // the widgets stay; only their places go
    for (int c = 0; c < m_cards->columnCount(); ++c)
        m_cards->setColumnStretch(c, 0);
    for (int r = 0; r < m_cards->rowCount(); ++r)
        m_cards->setRowStretch(r, 0);
    m_columns = columns();
    const bool grid = gallery();
    int row = 0, col = 0;
    QString section;
    QSet<QString> usedHeadings;
    if (m_order.isEmpty()) {
        m_cards->addWidget(m_empty, row++, 0, 1, m_columns);
    } else {
        for (const QString &key : std::as_const(m_order)) {
            const CardWidgets &w = m_widgets[key];
            if (grid && w.file != section) {
                section = w.file;
                if (col > 0) {
                    ++row;
                    col = 0;
                }
                QLabel *h = m_headings.value(section);
                if (!h) {
                    h = new QLabel(m_cardsHost);
                    h->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
                    h->setCursor(Qt::PointingHandCursor);
                    h->setToolTip(section);
                    QFont f = h->font();
                    f.setBold(true);
                    h->setFont(f);
                    h->setText(QFileInfo(section).fileName().toHtmlEscaped());
                    h->installEventFilter(this);
                    m_headings.insert(section, h);
                }
                usedHeadings.insert(section);
                m_cards->addWidget(h, row++, 0, 1, m_columns);
            }
            m_cards->addWidget(w.frame, row, col, Qt::AlignTop);
            if (++col >= m_columns) {
                col = 0;
                ++row;
            }
        }
        if (col > 0)
            ++row;
    }
    for (auto it = m_headings.begin(); it != m_headings.end();) {
        if (usedHeadings.contains(it.key())) {
            it.value()->show();
            ++it;
        } else {
            it.value()->deleteLater();
            it = m_headings.erase(it);
        }
    }
    m_empty->setVisible(m_order.isEmpty());
    for (int c = 0; c < m_columns; ++c)
        m_cards->setColumnStretch(c, 1);
    m_cards->setRowStretch(row, 1);
    const int fit = fitHeight();
    for (const CardWidgets &w : std::as_const(m_widgets))
        w.image->setFitHeight(fit);
    updateColors();
}

void ComposePreviewPanel::updateColors()
{
    const Theme t = currentTheme();
    m_status->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
    m_empty->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
    m_notice->setStyleSheet(QStringLiteral("QFrame#previewNotice { border: 1px solid %1; border-radius: 8px; background: %2; }")
                                .arg(t.border.name(), t.panel.name()));
    for (const CardWidgets &w : std::as_const(m_widgets)) {
        w.detail->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
        w.time->setStyleSheet(QStringLiteral("color: %1;").arg(t.textMuted.name()));
        w.title->setStyleSheet(QStringLiteral("QLabel { color: %1; } QLabel:hover { color: %2; }").arg(t.editorFg.name(), t.accent.name()));
    }
}

void ComposePreviewPanel::setResolvers(const Resolver &views, const FrameResolver &frames)
{
    m_viewResolver = views;
    m_frameResolver = frames;
    for (const CardWidgets &w : std::as_const(m_widgets))
        w.image->setResolver(views);
}

ComposePreviewPanel::CardWidgets ComposePreviewPanel::makeCard(const Card &c)
{
    CardWidgets w;
    w.line = c.line;
    w.file = c.file;
    w.frame = new QFrame(m_cardsHost);
    auto *v = new QVBoxLayout(w.frame);
    v->setContentsMargins(0, 0, 0, 0);
    v->setSpacing(4);
    auto *top = new QHBoxLayout;
    top->setSpacing(6);
    w.title = new QLabel(w.frame);
    w.title->setWordWrap(true);
    w.title->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    w.title->setCursor(Qt::PointingHandCursor);
    w.title->setToolTip(tr("Go to the preview function"));
    QFont f = w.title->font();
    f.setBold(true);
    w.title->setFont(f);
    w.title->installEventFilter(this);
    top->addWidget(w.title, 1);
    w.time = new QLabel(w.frame);
    top->addWidget(w.time);
    auto *run = new QToolButton(w.frame);
    run->setAutoRaise(true);
    run->setToolTip(tr("Run this preview on the device (Run Preview)"));
    Icons::bind(run, QStringLiteral(":/new-icons/play.svg"));
    const QString key = c.key;
    connect(run, &QToolButton::clicked, this, [this, key] { emit runRequested(key); });
    top->addWidget(run);
    v->addLayout(top);
    w.detail = new QLabel(w.frame);
    w.detail->setWordWrap(true);
    w.detail->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    v->addWidget(w.detail);
    w.image = new PreviewImage(w.frame);
    w.image->setResolver(m_viewResolver);
    w.image->setZoom(m_zoom->currentData().toDouble());
    w.image->setFitHeight(fitHeight());
    connect(w.image, &PreviewImage::sourceRequested, this, &ComposePreviewPanel::sourceRequested);
    v->addWidget(w.image);
    w.error = new QLabel(w.frame);
    w.error->setWordWrap(true);
    // A long class name in a stack trace must not widen the panel (an island panel asks for no width).
    w.error->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    w.error->setMinimumWidth(0);
    w.error->setTextFormat(Qt::RichText);
    w.error->setTextInteractionFlags(Qt::TextBrowserInteraction);
    w.error->hide();
    connect(w.error, &QLabel::linkActivated, this, [this](const QString &link) {
        const QUrl u(link);
        emit sourceRequested(u.path(), u.fragment().toInt());
    });
    v->addWidget(w.error);
    return w;
}

bool ComposePreviewPanel::eventFilter(QObject *watched, QEvent *event)
{
    if (event->type() == QEvent::MouseButtonRelease)
        for (const CardWidgets &w : std::as_const(m_widgets))
            if (w.title == watched) {
                emit functionRequested(w.file, w.line);
                return true;
            }
    if (event->type() == QEvent::MouseButtonRelease)
        for (auto it = m_headings.cbegin(); it != m_headings.cend(); ++it)
            if (it.value() == watched) {
                emit functionRequested(it.key(), -1);
                return true;
            }
    return QWidget::eventFilter(watched, event);
}

void ComposePreviewPanel::setCards(const QString &file, const QList<Card> &cards)
{
    m_file = file;
    m_title->setFullText(file.isEmpty() ? tr("Compose Preview") : gallery() ? file : QFileInfo(file).fileName());
    QHash<QString, CardWidgets> keep;
    QList<QString> order;
    for (const Card &c : cards) {
        CardWidgets w = m_widgets.take(c.key);
        if (!w.frame)
            w = makeCard(c);
        w.line = c.line;
        w.file = c.file;
        w.title->setText(c.title.toHtmlEscaped());
        w.detail->setText(c.detail);
        w.detail->setVisible(!c.detail.isEmpty());
        keep.insert(c.key, w);
        order << c.key;
    }
    for (const CardWidgets &w : std::as_const(m_widgets))
        w.frame->deleteLater();
    m_widgets = keep;
    m_order = order;
    relayout();
}

void ComposePreviewPanel::setEmptyText(const QString &text)
{
    m_empty->setText(text);
}

void ComposePreviewPanel::setRendering(const QString &key)
{
    const CardWidgets w = m_widgets.value(key);
    if (!w.frame)
        return;
    w.image->setStale(true);
    w.time->setText(tr("drawing…"));
}

QString ComposePreviewPanel::errorHtml(const PreviewRenderer::Result &r) const
{
    const Theme t = currentTheme();
    QString html;
    for (const PreviewRenderer::Error &e : r.errors) {
        html += QStringLiteral("<p style='color:%1'>%2</p>").arg(t.danger.name(), e.message.toHtmlEscaped().replace(QLatin1Char('\n'), QLatin1String("<br>")));
        QStringList frames;
        int shown = 0;
        for (const PreviewRenderer::Frame &f : e.frames) {
            const QString path = m_frameResolver && !f.file.isEmpty() ? m_frameResolver(f.cls, f.file) : QString();
            const QString where = QStringLiteral("%1.%2").arg(f.cls.section(QLatin1Char('.'), -1), f.method).toHtmlEscaped();
            if (!path.isEmpty()) {
                QUrl u = QUrl::fromLocalFile(path);
                u.setFragment(QString::number(f.line));
                frames << QStringLiteral("at %1 (<a href='%2' style='color:%3'>%4:%5</a>)")
                              .arg(where, u.toString().toHtmlEscaped(), t.accent.name(), f.file.toHtmlEscaped())
                              .arg(f.line);
            } else if (shown < 3) {
                frames << QStringLiteral("<span style='color:%1'>at %2</span>").arg(t.textMuted.name(), where);
            } else {
                continue;
            }
            if (++shown >= 10)
                break;
        }
        if (!frames.isEmpty())
            html += QStringLiteral("<p style='margin-left:8px'>%1</p>").arg(frames.join(QStringLiteral("<br>")));
        if (html.size() > 20000)
            break;
    }
    return html;
}

void ComposePreviewPanel::setResult(const PreviewRenderer::Result &r, int dpi)
{
    const CardWidgets w = m_widgets.value(r.key);
    if (!w.frame)
        return;
    QPixmap img;
    if (!r.image.isEmpty())
        img.load(r.image);
    if (!img.isNull())
        w.image->setImage(img, dpi, r.views);
    else
        w.image->setStale(false);
    w.time->setText(r.ms > 0 ? tr("%1 ms").arg(r.ms) : QString());
    w.time->setToolTip(r.ms > 0 ? tr("Drawn in %1 ms").arg(r.ms) : QString());
    const QString html = r.errors.isEmpty() ? QString() : errorHtml(r);
    w.error->setText(html);
    w.error->setVisible(!html.isEmpty());
}

void ComposePreviewPanel::setStatus(const QString &text, const QString &tip)
{
    m_status->setFullText(text);
    m_status->setToolTip(tip.isEmpty() ? text : tip);
    m_status->setVisible(!text.isEmpty());
}

void ComposePreviewPanel::setNotice(const QString &text, const QString &action, bool error)
{
    const Theme t = currentTheme();
    m_noticeText->setText(text);
    m_noticeText->setStyleSheet(error ? QStringLiteral("color: %1;").arg(t.danger.name()) : QString());
    m_noticeButton->setText(action);
    m_noticeButton->setVisible(!action.isEmpty());
    m_notice->setVisible(!text.isEmpty());
    m_notice->parentWidget()->setVisible(!text.isEmpty());
}

void ComposePreviewPanel::setProgress(qint64 done, qint64 total)
{
    if (total < 0) {
        m_progress->hide();
        return;
    }
    m_progress->show();
    if (total == 0) {
        m_progress->setRange(0, 0);
        return;
    }
    m_progress->setRange(0, 1000);
    m_progress->setValue(int(done * 1000 / total));
    m_progress->setToolTip(tr("%1 of %2").arg(QLocale().formattedDataSize(done), QLocale().formattedDataSize(total)));
}

void ComposePreviewPanel::resizeEvent(QResizeEvent *event)
{
    QWidget::resizeEvent(event);
    if (columns() != m_columns) {
        relayout();
        return;
    }
    const int h = fitHeight();
    for (const CardWidgets &w : std::as_const(m_widgets))
        w.image->setFitHeight(h);
}

void ComposePreviewPanel::applyZoom()
{
    const double z = m_zoom->currentData().toDouble();
    m_scroll->setHorizontalScrollBarPolicy(z > 0 ? Qt::ScrollBarAsNeeded : Qt::ScrollBarAlwaysOff);
    for (const CardWidgets &w : std::as_const(m_widgets))
        w.image->setZoom(z);
}
