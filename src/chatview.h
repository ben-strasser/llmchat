// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_CHATVIEW_H
#define LLM_PENPAL_CHATVIEW_H

#include "session.h"

#include <QList>
#include <QScrollArea>
#include <QTimer>

class QVBoxLayout;
class QLabel;
class MessageWidget;

class ChatView : public QScrollArea {
    Q_OBJECT
public:
    explicit ChatView(QWidget *parent = nullptr);

    void setMessages(const QList<Message> &messages);
    void appendMessage(const Message &m);
    void updateMessage(int index, const Message &m, bool streaming);
    void setBusy(bool busy);
    void setMarkdown(bool on);
    void scrollToBottom();

signals:
    void editSaved(int index, const QString &text);
    void deleteRequested(int index);
    void regenerateRequested(int index);
    void continueRequested(int index);

protected:
    void resizeEvent(QResizeEvent *e) override;

private:
    int availableWidth() const;
    void updatePlaceholder();
    MessageWidget *insertMessage(int position, int index, const Message &m);
    void addOlder();
    void finishLayout(QWidget *w);
    void keepInPlace(QWidget *clicked, QWidget *w);

    QWidget *m_container;
    QVBoxLayout *m_layout;
    QLabel *m_placeholder;
    // A long chat takes seconds to lay out. The end is shown first, the older
    // messages are added above it bit by bit, so that the window stays usable.
    QList<Message> m_older;         // messages without a widget yet
    QList<MessageWidget *> m_items; // the messages after those
    QTimer m_olderTimer;
    bool m_busy = false;
    bool m_markdown = true;
    bool m_stickToBottom = true;
};

#endif // LLM_PENPAL_CHATVIEW_H
