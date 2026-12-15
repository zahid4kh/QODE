#pragma once

#include "android/PreviewRenderer.h"

#include <QFrame>
#include <QHash>
#include <QPixmap>
#include <QWidget>

#include <functional>

class ElidedLabel;
class QComboBox;
class QGridLayout;
class QLabel;
class QProgressBar;
class QPushButton;
class QScrollArea;
class QToolButton;
class QVBoxLayout;

// One rendered preview: the image at its size in dp (times the zoom, never wider than the panel), a checkerboard behind
// transparent parts, and the composable under the mouse outlined (ui-tooling's source boxes); a click asks for its source.
class PreviewImage : public QWidget
{
    Q_OBJECT
public:
    using Resolver = std::function<QString(const QString &fileName)>;
    explicit PreviewImage(QWidget *parent = nullptr);
    void setImage(const QPixmap &image, int dpi, const QList<PreviewRenderer::View> &views);
    void setZoom(double zoom); // 0 = fit the panel (at most 1 dp per pixel)
    void setFitHeight(int height); // Fit: the tallest it may be (the panel's height), 0 = no limit
    void setResolver(const Resolver &r) { m_resolver = r; }
    void setStale(bool stale);
    bool hasImage() const { return !m_image.isNull(); }
    bool hasHeightForWidth() const override { return true; }
    int heightForWidth(int width) const override;
    QSize sizeHint() const override;

signals:
    void sourceRequested(const QString &path, int line);

protected:
    void paintEvent(QPaintEvent *event) override;
    void mouseMoveEvent(QMouseEvent *event) override;
    void mousePressEvent(QMouseEvent *event) override;
    void leaveEvent(QEvent *event) override;

private:
    QSize shownSize(int width) const;
    int viewAt(const QPoint &pos) const;
    QString pathOf(const QString &fileName) const;

    QPixmap m_image;
    int m_dpi = 420;
    double m_zoom = 0;
    int m_fitHeight = 0;
    bool m_stale = false;
    QList<PreviewRenderer::View> m_views;
    int m_hover = -1;
    Resolver m_resolver;
    mutable QHash<QString, QString> m_paths;
};

// The right-hand island's Compose Preview panel (View > Compose Preview, the "Preview" lens on a @Preview): the previews
// of the Kotlin file in the editor, or (Whole module) a grid of every preview of its module under file headings, drawn by
// PreviewRenderer after each build. One card per rendering (a multipreview gives several, the Dark and 150% toggles add
// variants), with its exception when the composable failed. MainWindow fills it; the panel only shows.
class ComposePreviewPanel : public QWidget
{
    Q_OBJECT
public:
    using Resolver = PreviewImage::Resolver;
    // Frames of an exception: class + source file name → the project file, "" when not the project's.
    using FrameResolver = std::function<QString(const QString &cls, const QString &fileName)>;

    struct Card {
        QString key;     // MainWindow's name for it
        QString title;   // the function, "CounterPreview"
        QString detail;  // the configuration, "Dark · 150%"
        int line = 0;    // of the function, 0-based
        QString file;    // the function's file (the gallery's heading)
    };

    explicit ComposePreviewPanel(QWidget *parent = nullptr);

    void setResolvers(const Resolver &views, const FrameResolver &frames);
    // The file's previews; cards with a key already shown keep their image until it is drawn again.
    void setCards(const QString &file, const QList<Card> &cards);
    QString file() const { return m_file; }
    void setResult(const PreviewRenderer::Result &result, int dpi);
    void setRendering(const QString &key);  // a card being drawn again: its image dims
    void setStatus(const QString &text, const QString &tip = QString());
    // A notice above the cards (the library to download, a missing JDK, a failed build); `action` names its button
    // ("" for none). Empty `text` hides it.
    void setNotice(const QString &text, const QString &action = QString(), bool error = false);
    void setProgress(qint64 done, qint64 total); // the download's; total -1 hides the bar
    void setEmptyText(const QString &text);       // shown when there are no cards
    // The scope (this file / the whole module in a grid) and the variant toggles, without signals.
    void setOptions(bool gallery, bool dark, bool largeFont);
    bool gallery() const;

signals:
    void closeRequested();
    void refreshRequested();
    void noticeActionRequested();
    void sourceRequested(const QString &path, int line); // a box in an image, an exception's frame
    void functionRequested(const QString &file, int line); // a card's title: the preview function in its file
    void runRequested(const QString &key);                // ▶ on a card: run the preview on the device
    void optionsChanged(bool gallery, bool dark, bool largeFont);

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;

private:
    struct CardWidgets {
        QFrame *frame = nullptr;
        QLabel *title = nullptr, *detail = nullptr, *error = nullptr, *time = nullptr;
        PreviewImage *image = nullptr;
        int line = 0;
        QString file;
    };
    CardWidgets makeCard(const Card &c);
    void relayout();
    int columns() const;
    int fitHeight() const;
    void updateColors();
    void applyZoom();
    QString errorHtml(const PreviewRenderer::Result &r) const;

    QString m_file;
    ElidedLabel *m_title, *m_status;
    QToolButton *m_refresh, *m_close;
    QComboBox *m_zoom, *m_scope;
    QToolButton *m_dark, *m_largeFont;
    QFrame *m_notice;
    QLabel *m_noticeText, *m_empty;
    QPushButton *m_noticeButton;
    QProgressBar *m_progress;
    QScrollArea *m_scroll;
    QWidget *m_cardsHost;
    QGridLayout *m_cards;
    int m_columns = 1;
    QList<QString> m_order;
    QHash<QString, QLabel *> m_headings; // the gallery's file headings
    QHash<QString, CardWidgets> m_widgets;
    Resolver m_viewResolver;
    FrameResolver m_frameResolver;
};
