// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_MESSAGEWIDGET_H
#define LLM_PENPAL_MESSAGEWIDGET_H

#include "session.h"

#include <QTextBrowser>
#include <QTextObjectInterface>
#include <QTimer>
#include <QWidget>

class QFrame;
class QLabel;
class QPlainTextEdit;
class QPushButton;
class QToolButton;

// Read-only text view that is exactly as tall as its content, so the outer
// chat view does all the scrolling.
//
// It never loads images, but shows their description instead. Otherwise an answer could
// make the program open any file, on Windows even one on another computer.
class AutoHeightBrowser : public QTextBrowser, public QTextObjectInterface {
    Q_OBJECT
    Q_INTERFACES(QTextObjectInterface)
public:
    explicit AutoHeightBrowser(QWidget *parent = nullptr);
    int idealContentWidth();
    void fitToWidth(int w);

    // Replace Qt's own code for images.
    QSizeF intrinsicSize(QTextDocument *doc, int pos, const QTextFormat &format) override;
    void drawObject(QPainter *p, const QRectF &rect, QTextDocument *doc, int pos,
                    const QTextFormat &format) override;

protected:
    void wheelEvent(QWheelEvent *e) override;
    void contextMenuEvent(QContextMenuEvent *e) override;
};

class MessageWidget : public QWidget {
    Q_OBJECT
public:
    MessageWidget(int index, const Message &m, bool markdown, int availableWidth, QWidget *parent = nullptr);

    int index() const { return m_index; }
    void setMessage(const Message &m, bool streaming);
    void setAvailableWidth(int w);
    void setActionsEnabled(bool enabled);
    void setMarkdown(bool on); // answers only, false shows the raw text

signals:
    void editSaved(int index, const QString &text);
    void deleteRequested(int index);
    void regenerateRequested(int index);
    void continueRequested(int index);
    // The thinking text is about to disappear. button should end up where clicked was.
    void aboutToCollapse(QWidget *clicked, QWidget *button);

private:
    void render();
    void renderThinking();
    void relayout();
    void startEdit();
    void endEdit(bool save);
    void updateThinkingToggle();

    int m_index;
    Message m_msg;
    bool m_isUser;
    bool m_markdown;
    bool m_streaming = false;
    bool m_editing = false;
    int m_availWidth;

    QFrame *m_bubble;
    QWidget *m_headerRow;
    QLabel *m_header;
    QToolButton *m_copyBtn;
    QToolButton *m_editBtn;
    QToolButton *m_moreBtn;
    QToolButton *m_thinkToggle = nullptr; // below the thinking text, always visible
    QToolButton *m_thinkTop = nullptr;    // above it, only visible while it is open
    AutoHeightBrowser *m_think = nullptr;
    QString m_shownThinking; // text currently in m_think
    AutoHeightBrowser *m_body;
    QPlainTextEdit *m_editor;
    QWidget *m_editRow;
    QTimer m_renderTimer;
};

#endif // LLM_PENPAL_MESSAGEWIDGET_H
