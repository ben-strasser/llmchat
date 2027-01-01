// SPDX-License-Identifier: GPL-3.0-or-later
#include "chatview.h"
#include "messagewidget.h"

#include <QElapsedTimer>
#include <QLabel>
#include <QPointer>
#include <QResizeEvent>
#include <QScrollBar>
#include <QVBoxLayout>

static const int kMargin = 12;

ChatView::ChatView(QWidget *parent) : QScrollArea(parent)
{
    setWidgetResizable(true);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setFrameShape(QFrame::NoFrame);

    m_container = new QWidget(this);
    m_container->setBackgroundRole(QPalette::Base);
    m_container->setAutoFillBackground(true);
    m_layout = new QVBoxLayout(m_container);
    m_layout->setContentsMargins(kMargin, kMargin, kMargin, kMargin);
    m_layout->setSpacing(10);

    m_placeholder = new QLabel(tr("Type a message below to start the conversation."), m_container);
    m_placeholder->setAlignment(Qt::AlignCenter);
    QPalette pp = m_placeholder->palette();
    pp.setColor(QPalette::WindowText, palette().color(QPalette::PlaceholderText));
    m_placeholder->setPalette(pp);
    m_layout->addWidget(m_placeholder, 1);
    m_layout->addStretch(1);
    setWidget(m_container);

    m_olderTimer.setInterval(0);
    connect(&m_olderTimer, &QTimer::timeout, this, &ChatView::addOlder);

    // Follow new output while the user is at the bottom; stop following if they scroll up.
    QScrollBar *sb = verticalScrollBar();
    connect(sb, &QScrollBar::valueChanged, this,
            [this, sb](int v) { m_stickToBottom = v >= sb->maximum() - 24; });
    connect(sb, &QScrollBar::rangeChanged, this, [this, sb](int, int max) {
        if (m_stickToBottom)
            sb->setValue(max);
    });
}

// Always leaves room for the scroll bar. Otherwise all text has to be laid out
// again when the scroll bar appears.
int ChatView::availableWidth() const
{
    return maximumViewportSize().width() - verticalScrollBar()->sizeHint().width() - 2 * kMargin;
}

void ChatView::updatePlaceholder()
{
    m_placeholder->setVisible(m_items.isEmpty());
}

void ChatView::setMessages(const QList<Message> &messages)
{
    for (MessageWidget *w : m_items) {
        m_layout->removeWidget(w);
        w->hide();
        w->deleteLater();
    }
    m_items.clear();
    m_older = messages;
    // Fill the visible part now and the rest later.
    int height = 0;
    while (!m_older.isEmpty() && height < viewport()->height()) {
        const Message m = m_older.takeLast();
        m_items.prepend(insertMessage(0, int(m_older.size()), m));
        height += m_items.first()->sizeHint().height();
    }
    updatePlaceholder();
    scrollToBottom();
    if (m_older.isEmpty())
        m_olderTimer.stop();
    else
        m_olderTimer.start();
}

void ChatView::appendMessage(const Message &m)
{
    m_items.append(insertMessage(int(m_items.size()), int(m_older.size() + m_items.size()), m));
    updatePlaceholder();
}

MessageWidget *ChatView::insertMessage(int position, int index, const Message &m)
{
    auto *w = new MessageWidget(index, m, m_markdown, availableWidth(), m_container);
    w->setActionsEnabled(!m_busy);
    connect(w, &MessageWidget::editSaved, this, &ChatView::editSaved);
    connect(w, &MessageWidget::deleteRequested, this, &ChatView::deleteRequested);
    connect(w, &MessageWidget::regenerateRequested, this, &ChatView::regenerateRequested);
    connect(w, &MessageWidget::continueRequested, this, &ChatView::continueRequested);
    connect(w, &MessageWidget::aboutToCollapse, this, &ChatView::keepInPlace);
    m_layout->insertWidget(position + 1, w); // the placeholder comes first
    w->show();
    return w;
}

// Adds older messages for a few milliseconds without moving what is on the screen.
void ChatView::addOlder()
{
    QElapsedTimer time;
    time.start();
    MessageWidget *first = m_items.first();
    const int before = first->mapTo(viewport(), QPoint()).y();
    const bool stick = m_stickToBottom;
    while (!m_older.isEmpty() && time.elapsed() < 15) {
        const Message m = m_older.takeLast();
        m_items.prepend(insertMessage(0, int(m_older.size()), m));
    }
    finishLayout(first);
    if (stick) {
        scrollToBottom();
    } else {
        QScrollBar *sb = verticalScrollBar();
        sb->setValue(sb->value() + first->mapTo(viewport(), QPoint()).y() - before);
    }
    if (m_older.isEmpty())
        m_olderTimer.stop();
}

void ChatView::updateMessage(int index, const Message &m, bool streaming)
{
    const int item = index - int(m_older.size());
    if (index >= 0 && item < 0)
        m_older[index] = m;
    else if (item >= 0 && item < m_items.size())
        m_items[item]->setMessage(m, streaming);
}

// Applies pending layout changes around w now, so that only the final position is painted.
void ChatView::finishLayout(QWidget *w)
{
    for (QWidget *p = w->parentWidget(); p; p = p->parentWidget()) {
        if (p->layout()) {
            p->layout()->invalidate();
            p->layout()->activate();
        }
        if (p == m_container)
            break;
    }
    m_container->resize(m_container->width(),
                        qMax(viewport()->height(), m_container->sizeHint().height()));
    m_layout->activate();
}

// Scrolls so that w ends up where clicked is now, after the pending layout change.
void ChatView::keepInPlace(QWidget *clicked, QWidget *w)
{
    const int before = clicked->mapTo(viewport(), QPoint()).y();
    QPointer<QWidget> guard(w);
    QMetaObject::invokeMethod(this, [this, guard, before] {
        if (!guard)
            return;
        finishLayout(guard);
        QScrollBar *sb = verticalScrollBar();
        sb->setValue(sb->value() + guard->mapTo(viewport(), QPoint()).y() - before);
    }, Qt::QueuedConnection);
}

void ChatView::setBusy(bool busy)
{
    m_busy = busy;
    for (MessageWidget *w : m_items)
        w->setActionsEnabled(!busy);
}

void ChatView::setMarkdown(bool on)
{
    m_markdown = on;
    for (MessageWidget *w : m_items)
        w->setMarkdown(on);
}

void ChatView::scrollToBottom()
{
    m_stickToBottom = true;
    verticalScrollBar()->setValue(verticalScrollBar()->maximum());
}

void ChatView::resizeEvent(QResizeEvent *e)
{
    QScrollArea::resizeEvent(e);
    const int w = availableWidth();
    for (MessageWidget *m : m_items)
        m->setAvailableWidth(w);
}
