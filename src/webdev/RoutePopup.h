#pragma once

#include "webdev/WebRoutes.h"

#include <QElapsedTimer>
#include <QFrame>
#include <QHash>
#include <QList>

class QLabel;
class QLineEdit;
class QPushButton;
class QStackedWidget;
class RouteList;
struct Theme;

// The web preview's route list: drops down under the address bar when it is clicked (or from the route button) and
// lists what WebRoutes / ExpoRoutes found, one section per router, pages first, then API routes and generated files.
// Dynamic segments are drawn as chips; the open page is marked. Typing goes on in the address bar and filters the list
// (words, or a concrete URL path that a dynamic route matches); Up / Down choose, Enter opens. A route with
// parameters turns the popup into a small form for their values (the last value of each name is offered again).
class RoutePopup : public QFrame
{
    Q_OBJECT
public:
    RoutePopup(QLineEdit *address, QWidget *parent);

    void setSets(const QList<WebRouteSet> &sets);
    void setCurrentPath(const QString &path); // the open page's URL path, "" when none
    void setNote(const QString &note);        // a line at the bottom ("A screen behind a login …")
    void setFilter(const QString &text);      // the address bar's text; a full URL is reduced to its path
    void restyle(const Theme &t);

    void open();                             // under the address bar, the whole list
    void openRoute(const WebRoute &route);   // straight to the form for its parameters
    bool recentlyClosed() const;             // closed by the click that would open it again
    bool hasSelection() const;
    // The last value typed for each parameter name, offered again in the form (kept per project by WebPreview).
    void setValues(const QHash<QString, QString> &values) { m_values = values; }
    QHash<QString, QString> values() const { return m_values; }

signals:
    void routeChosen(const QString &urlPath);
    void fileRequested(const QString &file, int line); // relative to the app folder

protected:
    void keyPressEvent(QKeyEvent *event) override;
    bool event(QEvent *event) override;
    void hideEvent(QHideEvent *event) override;

private:
    void place();
    void activate(const WebRoute &route);
    void showForm(const WebRoute &route);
    void updateFormPreview();
    void submitForm();
    void backToList();

    QLineEdit *m_address;
    QStackedWidget *m_pages;
    RouteList *m_list;
    QLabel *m_footer;
    QString m_note;
    // The form.
    QWidget *m_form;
    QLabel *m_formTitle, *m_formPreview;
    QWidget *m_fields;
    QList<QPair<WebRoutes::Param, QLineEdit *>> m_edits;
    QPushButton *m_openBtn, *m_backBtn;
    WebRoute m_formRoute;
    bool m_formOnly = false; // opened straight on the form: Back closes
    bool m_replaceOnType = false; // the address still shows the page's URL: the first key typed replaces it
    QHash<QString, QString> m_values; // the last value typed for each parameter name
    QElapsedTimer m_closed;
};
