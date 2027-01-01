// SPDX-License-Identifier: GPL-3.0-or-later
#include "messagewidget.h"

#include <QAbstractTextDocumentLayout>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QElapsedTimer>
#include <QDesktopServices>
#include <QFontDatabase>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QMenu>
#include <QPainter>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTextBlock>
#include <QTextCursor>
#include <QTextDocument>
#include <QTextFrame>
#include <QTextTable>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWheelEvent>
#include <QtMath>

static const int kCodeBlockMarker = QTextFormat::UserProperty + 1;

static QColor mix(const QColor &a, const QColor &b, qreal t)
{
    return QColor::fromRgbF(float(a.redF() * (1 - t) + b.redF() * t),
                            float(a.greenF() * (1 - t) + b.greenF() * t),
                            float(a.blueF() * (1 - t) + b.blueF() * t));
}

static bool isCodeBlock(const QTextBlock &b)
{
    return b.blockFormat().hasProperty(kCodeBlockMarker);
}

// Give fenced/indented code blocks a background so they stand out.
static void styleCodeBlocks(QTextDocument *doc, const QPalette &pal)
{
    const QColor bg = mix(pal.color(QPalette::Base), pal.color(QPalette::Text), 0.07);
    QTextCursor cur(doc);
    cur.beginEditBlock();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        const QTextBlockFormat bf = b.blockFormat();
        if (!bf.hasProperty(QTextFormat::BlockCodeLanguage) && !bf.hasProperty(QTextFormat::BlockCodeFence))
            continue;
        QTextBlockFormat f;
        f.setBackground(bg);
        f.setLeftMargin(4);
        f.setRightMargin(4);
        f.setProperty(kCodeBlockMarker, true);
        cur.setPosition(b.position());
        cur.mergeBlockFormat(f);
    }
    // Tables: add some cell padding.
    for (QTextFrame *fr : doc->rootFrame()->childFrames()) {
        if (auto *t = qobject_cast<QTextTable *>(fr)) {
            QTextTableFormat tf = t->format();
            tf.setCellPadding(4);
            tf.setCellSpacing(0);
            tf.setBorderCollapse(true);
            tf.setBorderBrush(mix(pal.color(QPalette::Base), pal.color(QPalette::Text), 0.3));
            t->setFormat(tf);
        }
    }
    cur.endEditBlock();
}

// ---------------------------------------------------------------------------

AutoHeightBrowser::AutoHeightBrowser(QWidget *parent) : QTextBrowser(parent)
{
    setFrameShape(QFrame::NoFrame);
    setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setHorizontalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    setSizePolicy(QSizePolicy::Fixed, QSizePolicy::Fixed);
    setLineWrapMode(QTextEdit::WidgetWidth);
    setWordWrapMode(QTextOption::WrapAtWordBoundaryOrAnywhere);
    setTextInteractionFlags(Qt::TextSelectableByMouse | Qt::TextSelectableByKeyboard
                            | Qt::LinksAccessibleByMouse | Qt::LinksAccessibleByKeyboard);
    setOpenLinks(false);
    connect(this, &QTextBrowser::anchorClicked, this, [](const QUrl &url) {
        const QString s = url.scheme();
        if (s == QLatin1String("http") || s == QLatin1String("https") || s == QLatin1String("mailto"))
            QDesktopServices::openUrl(url);
    });
    viewport()->setAutoFillBackground(false);
    setStyleSheet(QStringLiteral("QTextBrowser { background: transparent; }"));
    document()->documentLayout()->registerHandler(QTextFormat::ImageObject, this);
}

static QString imageText(const QTextFormat &format, const QFontMetricsF &fm)
{
    const QString alt = format.stringProperty(QTextFormat::ImageAltText).simplified();
    const QString text = alt.isEmpty() ? AutoHeightBrowser::tr("[image]")
                                       : AutoHeightBrowser::tr("[image: %1]").arg(alt);
    return fm.elidedText(text, Qt::ElideRight, 40 * fm.averageCharWidth());
}

QSizeF AutoHeightBrowser::intrinsicSize(QTextDocument *doc, int, const QTextFormat &format)
{
    const QFontMetricsF fm(doc->defaultFont());
    return QSizeF(fm.horizontalAdvance(imageText(format, fm)) + 1, fm.ascent()); // ends at the baseline
}

void AutoHeightBrowser::drawObject(QPainter *p, const QRectF &rect, QTextDocument *doc, int,
                                   const QTextFormat &format)
{
    p->save();
    p->setFont(doc->defaultFont());
    p->setPen(palette().color(QPalette::PlaceholderText));
    p->drawText(rect.bottomLeft(), imageText(format, QFontMetricsF(doc->defaultFont())));
    p->restore();
}

int AutoHeightBrowser::idealContentWidth()
{
    document()->setTextWidth(-1);
    return qCeil(document()->idealWidth() + 2 * document()->documentMargin()) + 2;
}

void AutoHeightBrowser::fitToWidth(int w)
{
    setFixedWidth(w);
    document()->setTextWidth(w);
    setFixedHeight(qCeil(document()->size().height()));
}

void AutoHeightBrowser::wheelEvent(QWheelEvent *e)
{
    e->ignore(); // let the surrounding chat view scroll
}

void AutoHeightBrowser::contextMenuEvent(QContextMenuEvent *e)
{
    QMenu *menu = createStandardContextMenu(e->pos());
    const QTextBlock clicked = cursorForPosition(e->pos()).block();
    if (isCodeBlock(clicked)) {
        QTextBlock first = clicked;
        while (first.previous().isValid() && isCodeBlock(first.previous()))
            first = first.previous();
        QStringList lines;
        for (QTextBlock b = first; b.isValid() && isCodeBlock(b); b = b.next())
            lines.append(b.text());
        QString code = lines.join(QLatin1Char('\n'));
        code.replace(QChar::LineSeparator, QLatin1Char('\n'));
        QAction *act = new QAction(tr("Copy code block"), menu);
        connect(act, &QAction::triggered, [code] { QApplication::clipboard()->setText(code); });
        QAction *firstAct = menu->actions().isEmpty() ? nullptr : menu->actions().first();
        menu->insertAction(firstAct, act);
        menu->insertSeparator(firstAct);
    }
    menu->exec(e->globalPos());
    delete menu;
}

// ---------------------------------------------------------------------------

static QToolButton *makeToolButton(const QString &text, const QString &tip, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setText(text);
    b->setToolTip(tip);
    b->setAutoRaise(true);
    return b;
}

static QToolButton *makeArrowButton(Qt::ArrowType arrow, QWidget *parent)
{
    auto *b = new QToolButton(parent);
    b->setAutoRaise(true);
    b->setToolButtonStyle(Qt::ToolButtonTextBesideIcon);
    b->setArrowType(arrow);
    // The Windows styles fill the whole icon area with the arrow.
    const int size = b->fontMetrics().height() * 2 / 3;
    b->setIconSize(QSize(size, size));
    return b;
}

MessageWidget::MessageWidget(int index, const Message &m, bool markdown, int availableWidth, QWidget *parent)
    : QWidget(parent), m_index(index), m_msg(m), m_isUser(m.role == QLatin1String("user")), m_markdown(markdown),
      m_availWidth(availableWidth)
{
    const QPalette pal = palette();
    const QColor base = pal.color(QPalette::Base);
    const QColor bubbleBg = m_isUser ? mix(base, pal.color(QPalette::Highlight), 0.16)
                                     : mix(base, pal.color(QPalette::Text), 0.035);
    const QColor border = mix(base, pal.color(QPalette::Text), 0.15);

    m_bubble = new QFrame(this);
    m_bubble->setObjectName(QStringLiteral("bubble"));
    m_bubble->setStyleSheet(QStringLiteral("#bubble { background: %1; border: 1px solid %2; border-radius: 8px; }")
                                .arg(bubbleBg.name(), border.name()));
    auto *bl = new QVBoxLayout(m_bubble);
    bl->setContentsMargins(8, 4, 8, 8);
    bl->setSpacing(2);

    // Header: role/model + actions
    m_headerRow = new QWidget(m_bubble);
    auto *hl = new QHBoxLayout(m_headerRow);
    hl->setContentsMargins(0, 0, 0, 0);
    hl->setSpacing(0);
    m_header = new QLabel(m_headerRow);
    QPalette hp = m_header->palette();
    hp.setColor(QPalette::WindowText, pal.color(QPalette::PlaceholderText));
    m_header->setPalette(hp);
    QFont hf = m_header->font();
    hf.setPointSizeF(hf.pointSizeF() * 0.9);
    m_header->setFont(hf);
    m_copyBtn = makeToolButton(tr("Copy"), tr("Copy the whole message as text"), m_headerRow);
    m_editBtn = makeToolButton(tr("Edit"), tr("Edit this message"), m_headerRow);
    m_moreBtn = makeToolButton(QStringLiteral("…"), tr("More actions"), m_headerRow);
    m_moreBtn->setPopupMode(QToolButton::InstantPopup);
    auto *menu = new QMenu(m_moreBtn);
    menu->addAction(m_isUser ? tr("Resend from here") : tr("Regenerate"), this,
                    [this] { emit regenerateRequested(m_index); });
    if (!m_isUser)
        menu->addAction(tr("Continue answer"), this, [this] { emit continueRequested(m_index); });
    menu->addAction(tr("Delete message"), this, [this] { emit deleteRequested(m_index); });
    m_moreBtn->setMenu(menu);
    m_moreBtn->setStyleSheet(QStringLiteral("QToolButton::menu-indicator { image: none; }"));
    hl->addWidget(m_header);
    hl->addSpacing(fontMetrics().height() * 2 / 3); // short messages leave no other gap
    hl->addStretch(1);
    hl->addWidget(m_copyBtn);
    hl->addWidget(m_editBtn);
    hl->addWidget(m_moreBtn);
    bl->addWidget(m_headerRow);

    connect(m_copyBtn, &QToolButton::clicked, this,
            [this] { QApplication::clipboard()->setText(m_msg.content); });
    connect(m_editBtn, &QToolButton::clicked, this, &MessageWidget::startEdit);

    // Thinking (assistant only), collapsed by default
    if (!m_isUser) {
        m_thinkToggle = makeArrowButton(Qt::RightArrow, m_bubble);
        m_thinkToggle->setCheckable(true);
        m_thinkToggle->setChecked(false);
        m_think = new AutoHeightBrowser(m_bubble);
        m_think->setStyleSheet(QStringLiteral("QTextBrowser { background: transparent; color: %1; border-left: 2px solid %2; }")
                                   .arg(mix(base, pal.color(QPalette::Text), 0.55).name(), border.name()));
        m_think->hide();
        // One button at each end of the text, so that a long text is easy to close.
        m_thinkTop = makeArrowButton(Qt::DownArrow, m_bubble);
        m_thinkTop->hide();
        connect(m_thinkTop, &QToolButton::clicked, this, [this] {
            emit aboutToCollapse(m_thinkTop, m_thinkToggle);
            QSignalBlocker block(this); // the position is already taken care of
            m_thinkToggle->setChecked(false);
        });
        bl->addWidget(m_thinkTop);
        bl->addWidget(m_think);
        bl->addWidget(m_thinkToggle);
        connect(m_thinkToggle, &QToolButton::toggled, this, [this](bool on) {
            if (!on)
                emit aboutToCollapse(m_thinkToggle, m_thinkToggle);
            m_thinkToggle->setArrowType(on ? Qt::UpArrow : Qt::RightArrow);
            renderThinking();
            m_think->setVisible(on);
            m_thinkTop->setVisible(on);
            relayout();
        });
    }

    m_body = new AutoHeightBrowser(m_bubble);
    bl->addWidget(m_body);

    // Editor (hidden unless editing)
    m_editor = new QPlainTextEdit(m_bubble);
    m_editor->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    m_editor->hide();
    bl->addWidget(m_editor);
    m_editRow = new QWidget(m_bubble);
    auto *el = new QHBoxLayout(m_editRow);
    el->setContentsMargins(0, 4, 0, 0);
    auto *saveBtn = new QPushButton(tr("Save"), m_editRow);
    auto *cancelBtn = new QPushButton(tr("Cancel"), m_editRow);
    el->addStretch(1);
    el->addWidget(cancelBtn);
    el->addWidget(saveBtn);
    m_editRow->hide();
    bl->addWidget(m_editRow);
    connect(saveBtn, &QPushButton::clicked, this, [this] { endEdit(true); });
    connect(cancelBtn, &QPushButton::clicked, this, [this] { endEdit(false); });

    auto *outer = new QHBoxLayout(this);
    outer->setContentsMargins(0, 0, 0, 0);
    if (m_isUser) {
        outer->addStretch(1);
        outer->addWidget(m_bubble);
    } else {
        outer->addWidget(m_bubble);
        outer->addStretch(1);
    }

    m_renderTimer.setSingleShot(true);
    m_renderTimer.setInterval(100);
    connect(&m_renderTimer, &QTimer::timeout, this, &MessageWidget::render);

    render();
}

void MessageWidget::setMessage(const Message &m, bool streaming)
{
    m_msg = m;
    m_streaming = streaming;
    if (streaming) {
        // Re-rendering markdown is costly for long answers; batch updates.
        if (!m_renderTimer.isActive())
            m_renderTimer.start();
    } else {
        m_renderTimer.stop();
        render();
    }
}

void MessageWidget::setAvailableWidth(int w)
{
    if (w == m_availWidth)
        return;
    m_availWidth = w;
    relayout();
}

void MessageWidget::setActionsEnabled(bool enabled)
{
    m_editBtn->setEnabled(enabled);
    m_moreBtn->setEnabled(enabled);
}

void MessageWidget::setMarkdown(bool on)
{
    if (on == m_markdown)
        return;
    m_markdown = on;
    if (!m_isUser)
        render();
}

void MessageWidget::updateThinkingToggle()
{
    if (!m_thinkToggle)
        return;
    const bool has = !m_msg.reasoning.isEmpty();
    m_thinkToggle->setVisible(has);
    const bool thinkingNow = m_streaming && m_msg.content.isEmpty();
    m_thinkToggle->setText(thinkingNow ? tr("Thinking…") : tr("Thinking"));
    m_think->setVisible(has && m_thinkToggle->isChecked());
    m_thinkTop->setText(m_thinkToggle->text());
    m_thinkTop->setVisible(has && m_thinkToggle->isChecked());
}

// Thinking can get very long: do nothing while it is collapsed, and only append new text.
void MessageWidget::renderThinking()
{
    if (!m_think || !m_thinkToggle->isChecked() || m_shownThinking == m_msg.reasoning)
        return;
    if (!m_shownThinking.isEmpty() && m_msg.reasoning.startsWith(m_shownThinking)) {
        QTextCursor end(m_think->document());
        end.movePosition(QTextCursor::End);
        end.insertText(m_msg.reasoning.mid(m_shownThinking.size()));
    } else {
        m_think->setPlainText(m_msg.reasoning);
    }
    m_shownThinking = m_msg.reasoning;
}

void MessageWidget::render()
{
    QElapsedTimer cost;
    cost.start();
    QString head = m_isUser ? tr("You") : tr("Assistant");
    if (!m_isUser && !m_msg.model.isEmpty())
        head += QStringLiteral(" · ") + m_msg.model;
    m_header->setText(head);

    if (m_isUser) {
        // User input is shown verbatim: pasted code must not be mangled by markdown.
        m_body->setPlainText(m_msg.content);
    } else {
        if (m_msg.content.isEmpty() && m_streaming) {
            m_body->setPlainText(QStringLiteral("…"));
        } else if (!m_markdown) {
            m_body->document()->setPlainText(m_msg.content);
        } else {
            m_body->document()->setMarkdown(
                m_msg.content,
                QTextDocument::MarkdownFeatures(QTextDocument::MarkdownDialectGitHub
                                                | QTextDocument::MarkdownNoHTML));
            styleCodeBlocks(m_body->document(), palette());
        }
        renderThinking();
    }
    m_body->setVisible(!m_editing && !(m_isUser == false && m_msg.content.isEmpty() && !m_streaming
                                       && !m_msg.reasoning.isEmpty()));
    updateThinkingToggle();
    relayout();
    // Long answers take longer to render, so render them less often.
    m_renderTimer.setInterval(int(qBound(qint64(100), 8 * cost.elapsed(), qint64(1000))));
}

void MessageWidget::relayout()
{
    const int chrome = 8 + 8 + 2; // bubble margins + border
    const qreal frac = m_isUser ? 0.78 : 0.95;
    const int maxContent = qMax(160, int(m_availWidth * frac) - chrome);
    int w = maxContent;
    if (m_editing) {
        m_editor->setFixedWidth(maxContent);
        int lines = m_editor->document()->blockCount();
        const int lh = m_editor->fontMetrics().lineSpacing();
        m_editor->setFixedHeight(qBound(120, lines * lh + 20, 450));
        return;
    }
    if (m_isUser)
        w = qBound(m_headerRow->minimumSizeHint().width(), m_body->idealContentWidth(), maxContent);
    m_body->fitToWidth(w);
    if (m_think && m_think->isVisible())
        m_think->fitToWidth(w);
}

void MessageWidget::startEdit()
{
    if (m_editing)
        return;
    m_editing = true;
    m_editor->setPlainText(m_msg.content);
    m_body->hide();
    m_editor->show();
    m_editRow->show();
    m_copyBtn->setEnabled(false);
    m_editBtn->setEnabled(false);
    m_moreBtn->setEnabled(false);
    relayout();
    m_editor->setFocus();
}

void MessageWidget::endEdit(bool save)
{
    if (!m_editing)
        return;
    m_editing = false;
    m_editor->hide();
    m_editRow->hide();
    m_body->show();
    m_copyBtn->setEnabled(true);
    m_editBtn->setEnabled(true);
    m_moreBtn->setEnabled(true);
    if (save && m_editor->toPlainText() != m_msg.content)
        emit editSaved(m_index, m_editor->toPlainText()); // owner calls setMessage()
    else
        render();
}
