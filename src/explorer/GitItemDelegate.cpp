#include "GitItemDelegate.h"

#include "git/GitRepository.h"
#include "project/ProjectModel.h"
#include "settings/SettingsManager.h"

#include <QApplication>
#include <QPainter>

GitItemDelegate::GitItemDelegate(GitRepository *repo, QObject *parent)
    : QStyledItemDelegate(parent)
    , m_repo(repo)
    , m_theme(Theme::byName(SettingsManager::instance().theme()))
{
    connect(&SettingsManager::instance(), &SettingsManager::themeChanged, this,
            [this](const QString &name) { m_theme = Theme::byName(name); });
}

void GitItemDelegate::paint(QPainter *p, const QStyleOptionViewItem &option, const QModelIndex &index) const
{
    const QString path = index.data(ProjectModel::PathRole).toString();
    const GitPathState st = m_repo && m_repo->isRepo() && !path.isEmpty() ? m_repo->stateOf(path) : GitPathState{};
    const QString suffix = index.data(ProjectModel::SuffixRole).toString();
    if (st.kind == GitKind::None && suffix.isEmpty()) {
        QStyledItemDelegate::paint(p, option, index);
        return;
    }

    QStyleOptionViewItem opt = option;
    initStyleOption(&opt, index);
    const QWidget *w = opt.widget;
    QStyle *style = w ? w->style() : QApplication::style();
    const QString text = opt.text;
    QRect textRect = style->subElementRect(QStyle::SE_ItemViewItemText, &opt, w);
    opt.text.clear();
    style->drawControl(QStyle::CE_ItemViewItem, &opt, p, w); // background, selection, icon

    p->save();
    p->setRenderHint(QPainter::Antialiasing);
    p->setFont(opt.font);
    const QFontMetrics fm(opt.font);
    const bool selected = opt.state & QStyle::State_Selected;
    const QColor color = st.kind != GitKind::None ? m_theme.gitColor(st.kind)
                                                  : opt.palette.color(QPalette::Normal, selected ? QPalette::HighlightedText : QPalette::Text);
    const int cy = opt.rect.center().y();
    int right = opt.rect.right() - 8;

    if (st.kind != GitKind::None && st.kind != GitKind::Ignored) {
        if (st.isFolder) {
            p->setPen(Qt::NoPen);
            p->setBrush(color);
            p->drawEllipse(QPoint(right - 3, cy), 3, 3);
            right -= 12;
        } else {
            // Unstaged / untracked marker (plain letter), then the staged one (filled pill) to its left.
            const QChar unstaged = st.untracked ? QLatin1Char('U') : st.unstaged;
            if (st.kind == GitKind::Conflicted || st.isUnstaged() || st.untracked) {
                const QChar letter = st.kind == GitKind::Conflicted ? QLatin1Char('!') : unstaged;
                const GitKind k = st.kind == GitKind::Conflicted ? GitKind::Conflicted : gitKindOfCode(st.untracked ? QLatin1Char('?') : st.unstaged);
                p->setPen(m_theme.gitColor(k));
                QFont f = opt.font;
                f.setBold(true);
                p->setFont(f);
                const int wd = QFontMetrics(f).horizontalAdvance(letter);
                p->drawText(QRect(right - wd, opt.rect.top(), wd, opt.rect.height()), Qt::AlignCenter, QString(letter));
                right -= wd + 6;
            }
            if (st.isStaged()) {
                const QColor fill = m_theme.gitColor(gitKindOfCode(st.staged));
                const QRect pill(right - 14, cy - 7, 14, 14);
                p->setPen(Qt::NoPen);
                p->setBrush(fill);
                p->drawRoundedRect(pill, 3, 3);
                QFont f = opt.font;
                f.setBold(true);
                f.setPointSizeF(qMax(6.0, opt.font.pointSizeF() - 1.5));
                p->setFont(f);
                p->setPen(m_theme.window);
                p->drawText(pill, Qt::AlignCenter, QString(gitBadgeLetter(st.staged)));
                right -= 20;
            }
        }
    }

    textRect.setRight(qMin(textRect.right(), right));
    p->setFont(opt.font);
    p->setPen(color);
    // The Android view's grey note after the name ("(Module :app)", "(androidTest)"): when both do not fit, the name
    // gives way first, as long as it keeps half the room.
    const int space = fm.horizontalAdvance(QLatin1Char(' '));
    const int suffixW = suffix.isEmpty() ? 0 : fm.horizontalAdvance(suffix) + space;
    const int nameRoom = suffixW && suffixW <= textRect.width() / 2 ? textRect.width() - suffixW : textRect.width();
    const QString name = fm.elidedText(text, Qt::ElideRight, nameRoom);
    p->drawText(textRect, Qt::AlignVCenter | Qt::AlignLeft, name);
    const int used = fm.horizontalAdvance(name) + space;
    if (suffixW && used < textRect.width()) {
        p->setPen(m_theme.textMuted);
        const QRect rest = textRect.adjusted(used, 0, 0, 0);
        p->drawText(rest, Qt::AlignVCenter | Qt::AlignLeft, fm.elidedText(suffix, Qt::ElideRight, rest.width()));
    }
    p->restore();
}
