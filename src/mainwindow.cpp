// SPDX-License-Identifier: GPL-3.0-or-later
#include "mainwindow.h"
#include "chatview.h"
#include "copymenu.h"
#include "settingsdialog.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QCloseEvent>
#include <QComboBox>
#include <QHBoxLayout>
#include <QKeyEvent>
#include <QLabel>
#include <QInputDialog>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QMenu>
#include <QMenuBar>
#include <QNetworkReply>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSettings>
#include <QShortcut>
#include <QSplitter>
#include <QTimer>
#include <QVBoxLayout>

#include <algorithm>

MainWindow::MainWindow(QWidget *parent) : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("llm-penpal"));
    m_config = AppConfig::load();

    // --- left: sessions ---
    auto *left = new QWidget(this);
    auto *ll = new QVBoxLayout(left);
    ll->setContentsMargins(6, 6, 0, 6);
    auto *newBtn = new QPushButton(tr("New chat"), left);
    newBtn->setToolTip(tr("Start a new chat (%1)").arg(QKeySequence(QKeySequence::New).toString(QKeySequence::NativeText)));
    m_sessionList = new QListWidget(left);
    m_sessionList->setContextMenuPolicy(Qt::CustomContextMenu);
    m_sessionList->setTextElideMode(Qt::ElideRight);
    ll->addWidget(newBtn);
    ll->addWidget(m_sessionList, 1);

    // --- right: chat + input ---
    m_chat = new ChatView(this);

    auto *bottom = new QWidget(this);
    auto *bl = new QVBoxLayout(bottom);
    bl->setContentsMargins(6, 4, 6, 6);
    bl->setSpacing(4);
    m_errorBox = new QFrame(bottom);
    m_errorBox->setObjectName(QStringLiteral("errorBox"));
    m_errorBox->setStyleSheet(QStringLiteral("QFrame#errorBox { border: 1px solid #b00020; border-radius: 4px; }"));
    m_errorBox->hide();
    auto *el = new QHBoxLayout(m_errorBox);
    el->setContentsMargins(5, 5, 5, 5);
    m_error = new QLabel(m_errorBox);
    m_error->setWordWrap(true);
    makeCopyable(m_error);
    m_error->setStyleSheet(QStringLiteral("QLabel { color: #b00020; }"));
    m_recoverBtn = new QPushButton(m_errorBox);
    connect(m_recoverBtn, &QPushButton::clicked, this, [this] {
        if (canContinue())
            startRequest(true);
        else if (canRetry())
            startRequest();
    });
    el->addWidget(m_error, 1);
    el->addWidget(m_recoverBtn, 0, Qt::AlignBottom);
    m_input = new QPlainTextEdit(bottom);
    m_input->setPlaceholderText(tr("Type your message. Ctrl+Enter sends."));
    m_input->installEventFilter(this);

    auto *row = new QHBoxLayout;
    m_profileCombo = new QComboBox(bottom);
    m_profileCombo->setSizeAdjustPolicy(QComboBox::AdjustToContents);
    m_profileCombo->setToolTip(tr("Backend profile used for the next request"));
    m_status = new QLabel(bottom);
    QPalette sp = m_status->palette();
    sp.setColor(QPalette::WindowText, palette().color(QPalette::PlaceholderText));
    m_status->setPalette(sp);
    makeCopyable(m_status);
    m_status->setMinimumWidth(1); // long texts must not force the window wider
    m_context = new QLabel(bottom);
    m_context->setPalette(sp);
    m_context->setToolTip(tr("Tokens in the last request of this chat, including its answer and thinking,\n"
                             "and how many fit into the model's context, if the server reports that."));
    m_sendBtn = new QPushButton(tr("Send"), bottom);
    m_sendBtn->setDefault(false);
    m_sendBtn->setMinimumWidth(90);
    row->addWidget(m_profileCombo);
    row->addWidget(m_status, 1);
    row->addWidget(m_context);
    row->addWidget(m_sendBtn);

    bl->addWidget(m_errorBox);
    bl->addWidget(m_input, 1);
    bl->addLayout(row);

    auto *rightSplit = new QSplitter(Qt::Vertical, this);
    rightSplit->addWidget(m_chat);
    rightSplit->addWidget(bottom);
    rightSplit->setStretchFactor(0, 1);
    rightSplit->setStretchFactor(1, 0);
    rightSplit->setCollapsible(0, false);
    rightSplit->setCollapsible(1, false);
    rightSplit->setSizes({600, 150});

    auto *mainSplit = new QSplitter(Qt::Horizontal, this);
    mainSplit->addWidget(left);
    mainSplit->addWidget(rightSplit);
    mainSplit->setStretchFactor(0, 0);
    mainSplit->setStretchFactor(1, 1);
    mainSplit->setSizes({230, 800});
    mainSplit->setObjectName(QStringLiteral("mainSplit"));
    rightSplit->setObjectName(QStringLiteral("rightSplit"));
    setCentralWidget(mainSplit);

    // --- connections ---
    connect(newBtn, &QPushButton::clicked, this, &MainWindow::newChat);
    connect(m_sessionList, &QListWidget::currentItemChanged, this, [this](QListWidgetItem *item) {
        if (!item)
            return;
        const QString id = item->data(Qt::UserRole).toString();
        // Later, because this changes the list that is just handling the event.
        QMetaObject::invokeMethod(this, [this, id] {
            const auto it = std::find_if(m_sessions.begin(), m_sessions.end(),
                                         [&id](const SessionPtr &s) { return s->id == id; });
            if (it != m_sessions.end() && *it != m_current)
                selectSession(SessionPtr(*it));
        }, Qt::QueuedConnection);
    });
    // Enter and Tab go from the list to the message field. Not itemActivated(), which
    // some desktops also emit for a click.
    for (const Qt::Key key : {Qt::Key_Return, Qt::Key_Enter})
        connect(new QShortcut(key, m_sessionList, nullptr, nullptr, Qt::WidgetShortcut), &QShortcut::activated,
                this, [this] { m_input->setFocus(); });
    setTabOrder(m_sessionList, m_input);
    connect(m_sessionList, &QListWidget::customContextMenuRequested, this, [this](const QPoint &pos) {
        QListWidgetItem *it = m_sessionList->itemAt(pos);
        if (!it)
            return;
        const QString id = it->data(Qt::UserRole).toString();
        QMenu menu;
        const auto found = std::find_if(m_sessions.begin(), m_sessions.end(),
                                        [&id](const SessionPtr &s) { return s->id == id; });
        if (found == m_sessions.end())
            return;
        const SessionPtr s = *found;
        menu.addAction(tr("Rename chat…"), this, [this, s] { renameSession(s); });
        menu.addAction(tr("Duplicate chat"), this, [this, s] { duplicateSession(s); });
        menu.addAction(tr("Delete chat…"), this, [this, s] { deleteSession(s); });
        menu.exec(m_sessionList->viewport()->mapToGlobal(pos));
    });
    connect(m_sendBtn, &QPushButton::clicked, this, &MainWindow::onSend);
    connect(m_profileCombo, &QComboBox::currentTextChanged, this, [this](const QString &name) {
        if (name.isEmpty() || name == m_config.activeProfile)
            return;
        m_config.activeProfile = name;
        m_config.save();
        m_current->profile = name;
        saveSession(*m_current, false);
        fetchContextSize();
        updateContextLabel();
    });

    connect(m_chat, &ChatView::editSaved, this, &MainWindow::onEditSaved);
    connect(m_chat, &ChatView::deleteRequested, this, &MainWindow::onDeleteMessage);
    connect(m_chat, &ChatView::regenerateRequested, this, &MainWindow::onRegenerate);
    connect(m_chat, &ChatView::continueRequested, this, &MainWindow::onContinue);

    createMenus();

    // --- restore state ---
    QSettings s(AppConfig::configFilePath(), QSettings::IniFormat);
    if (!restoreGeometry(s.value(QStringLiteral("window/geometry")).toByteArray()))
        resize(1100, 760);
    mainSplit->restoreState(s.value(QStringLiteral("window/mainSplit")).toByteArray());
    rightSplit->restoreState(s.value(QStringLiteral("window/rightSplit")).toByteArray());

    populateProfiles();
    loadSessions();
    fetchContextSize();
    m_input->setFocus();
}

void MainWindow::createMenus()
{
    QMenu *file = menuBar()->addMenu(tr("&File"));
    file->addAction(tr("&New chat"), this, &MainWindow::newChat)->setShortcut(QKeySequence::New);
    file->addAction(tr("&Rename chat…"), this, [this] { renameSession(m_current); })
        ->setShortcut(QKeySequence(Qt::Key_F2));
    file->addAction(tr("D&uplicate chat"), this, [this] { duplicateSession(m_current); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_D));
    file->addAction(tr("&Delete chat…"), this, [this] { deleteSession(m_current); })
        ->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_F12)); // hard to press by accident
    file->addSeparator();
    file->addAction(tr("&Settings…"), this, &MainWindow::openSettings);
    file->addSeparator();
    file->addAction(tr("&Quit"), this, &MainWindow::close)->setShortcut(QKeySequence(Qt::CTRL | Qt::Key_Q));

    QMenu *view = menuBar()->addMenu(tr("&View"));
    QAction *markdown = view->addAction(tr("Show as &Markdown"));
    markdown->setCheckable(true);
    markdown->setChecked(m_config.showMarkdown);
    m_chat->setMarkdown(m_config.showMarkdown);
    connect(markdown, &QAction::toggled, this, [this](bool on) {
        m_config.showMarkdown = on;
        m_config.save();
        m_chat->setMarkdown(on);
    });

    QMenu *answer = menuBar()->addMenu(tr("&Answer"));
    m_sendAction = answer->addAction(tr("S&end"), this, &MainWindow::onSend);
    m_sendAction->setShortcuts({QKeySequence(Qt::CTRL | Qt::Key_Enter), QKeySequence(Qt::CTRL | Qt::Key_Return)});
    // Only while typing a message, not while editing an older one.
    m_sendAction->setShortcutContext(Qt::WidgetShortcut);
    m_input->addAction(m_sendAction);
    m_stopAction = answer->addAction(tr("&Stop"), this, [this] { stopStream(m_current.get()); });
    m_stopAction->setShortcut(QKeySequence(Qt::Key_Escape));
    m_stopAction->setEnabled(false);
    QAction *cont = answer->addAction(tr("&Continue"), this,
                                      [this] { onContinue(int(m_current->messages.size()) - 1); });
    QAction *regen = answer->addAction(tr("&Regenerate"), this,
                                       [this] { onRegenerate(int(m_current->messages.size()) - 1); });
    connect(answer, &QMenu::aboutToShow, this, [this, cont, regen] {
        cont->setEnabled(canContinue());
        regen->setEnabled(!isBusy() && !m_current->messages.isEmpty());
    });

    QMenu *help = menuBar()->addMenu(tr("&Help"));
    help->addAction(tr("&About llm-penpal"), this, [this] {
        QMessageBox::about(this, tr("About llm-penpal"),
                           tr("<b>llm-penpal %1</b><p>A small chat client for OpenAI-compatible servers.</p>"
                              "<p>License: GNU GPL version 3 or later</p>")
                               .arg(QApplication::applicationVersion()));
    });
}

// ---------------------------------------------------------------------------
// Sessions

void MainWindow::loadSessions()
{
    m_store = std::make_unique<SessionStore>(m_config.sessionsDir);
    QStringList errors;
    m_sessions = m_store->loadAll(&errors);
    m_current.reset();
    showLatest();
    if (!errors.isEmpty())
        showError(tr("Some session files could not be read:\n") + errors.join(QLatin1Char('\n')));
}

void MainWindow::showLatest()
{
    const auto latest = std::max_element(m_sessions.begin(), m_sessions.end(),
                                         [](const SessionPtr &a, const SessionPtr &b) { return a->updated < b->updated; });
    if (latest == m_sessions.end())
        newChat();
    else
        selectSession(SessionPtr(*latest));
}

void MainWindow::refreshSessionList()
{
    std::stable_sort(m_sessions.begin(), m_sessions.end(),
                     [](const SessionPtr &a, const SessionPtr &b) { return a->updated > b->updated; });
    // Change only what is different. Rebuilding the list makes it flicker.
    QSignalBlocker block(m_sessionList);
    while (m_sessionList->count() > int(m_sessions.size()))
        delete m_sessionList->takeItem(m_sessionList->count() - 1);
    while (m_sessionList->count() < int(m_sessions.size()))
        m_sessionList->addItem(QString());
    for (int i = 0; i < int(m_sessions.size()); ++i) {
        const SessionPtr &s = m_sessions[i];
        QListWidgetItem *it = m_sessionList->item(i);
        it->setText((streamOf(s.get()) ? QStringLiteral("● ") : QString()) + s->title);
        it->setData(Qt::UserRole, s->id);
        it->setToolTip(s->updated.toString(QStringLiteral("yyyy-MM-dd HH:mm"))
                       + (s->filePath.isEmpty() ? QString() : QStringLiteral("\n") + s->filePath));
        if (s == m_current)
            m_sessionList->setCurrentRow(i);
    }
}

void MainWindow::selectSession(SessionPtr s)
{
    m_current = s;
    clearError();
    selectProfileOf(*s);
    m_chat->setMessages(s->messages);
    const Stream *st = streamOf(s.get());
    setBusy(st != nullptr);
    if (st) {
        m_chat->updateMessage(st->index, s->messages[st->index], true);
        m_status->setText(st->status);
        m_chat->scrollToBottom();
    } else {
        const auto it = m_outcomes.find(s.get());
        m_status->setText(it == m_outcomes.end() ? QString() : it->second.status);
        if (it != m_outcomes.end() && !it->second.error.isEmpty())
            showError(it->second.error, true);
    }
    updateContextLabel();
    refreshSessionList();
}

void MainWindow::newChat()
{
    SessionPtr s = Session::create();
    s->profile = m_config.activeProfile;
    addSession(s);
}

void MainWindow::duplicateSession(SessionPtr s)
{
    addSession(Session::copyOf(*s));
}

void MainWindow::addSession(SessionPtr s)
{
    m_sessions.push_back(s);
    selectSession(s);
    saveSession(*s); // after selectSession(), which clears the error message
    refreshSessionList();
    m_input->setFocus();
}

void MainWindow::deleteSession(SessionPtr s)
{
    if (m_config.confirmDelete) {
        QMessageBox box(QMessageBox::Question, tr("Delete chat"),
                        tr("Delete the chat \"%1\"?\n\nIt cannot be restored.").arg(s->title),
                        QMessageBox::Yes | QMessageBox::No, this);
        box.setTextFormat(Qt::PlainText); // the title can contain anything
        box.setDefaultButton(QMessageBox::No);
        auto *dontAsk = new QCheckBox(tr("Do not ask again"), &box);
        dontAsk->setToolTip(tr("You can turn the question back on in the settings."));
        box.setCheckBox(dontAsk);
        if (box.exec() != QMessageBox::Yes)
            return;
        if (dontAsk->isChecked()) {
            m_config.confirmDelete = false;
            m_config.save();
        }
    }
    stopStream(s.get());
    m_outcomes.erase(s.get());
    if (!m_store->remove(*s)) {
        showError(tr("Could not delete %1").arg(s->filePath));
        return;
    }
    // Go on with the next chat in the list.
    const auto next = m_sessions.erase(std::find(m_sessions.begin(), m_sessions.end(), s));
    if (s != m_current)
        refreshSessionList();
    else if (m_sessions.empty())
        newChat();
    else
        selectSession(next == m_sessions.end() ? SessionPtr(m_sessions.back()) : SessionPtr(*next));
}

void MainWindow::renameSession(SessionPtr s)
{
    bool ok = false;
    const QString title = QInputDialog::getText(this, tr("Rename chat"),
                                                tr("Title:"), QLineEdit::Normal, s->title, &ok).simplified();
    if (!ok || title.isEmpty() || title == s->title)
        return;
    s->title = title;
    saveSession(*s, false);
    refreshSessionList();
}

// changed: move the chat to the top of the list. Not for a new title and the like.
void MainWindow::saveSession(Session &s, bool changed)
{
    if (changed)
        s.updated = QDateTime::currentDateTime();
    QString err;
    if (!m_store->save(s, &err))
        showError(tr("Could not save chat: %1").arg(err));
}

// ---------------------------------------------------------------------------
// Profiles / settings

void MainWindow::populateProfiles()
{
    QSignalBlocker block(m_profileCombo);
    m_profileCombo->clear();
    for (const Profile &p : m_config.profiles)
        m_profileCombo->addItem(p.name);
    m_profileCombo->setCurrentIndex(m_config.activeIndex());
}

// Selects the profile last used in this chat. If it no longer exists, for example because
// it was renamed, one with the same model. Otherwise the selection stays as it is.
void MainWindow::selectProfileOf(const Session &s)
{
    int index = m_profileCombo->findText(s.profile);
    for (auto m = s.messages.crbegin(); index < 0 && m != s.messages.crend(); ++m) {
        if (m->model.isEmpty())
            continue;
        if (currentProfile() && currentProfile()->model == m->model)
            return;
        for (int i = 0; index < 0 && i < m_config.profiles.size(); ++i)
            if (m_config.profiles[i].model == m->model)
                index = i;
        break;
    }
    if (index < 0 || index == m_profileCombo->currentIndex())
        return;
    QSignalBlocker block(m_profileCombo);
    m_profileCombo->setCurrentIndex(index);
    m_config.activeProfile = m_config.profiles[index].name;
    fetchContextSize();
}

const Profile *MainWindow::currentProfile() const
{
    const int i = m_profileCombo->currentIndex();
    if (i < 0 || i >= m_config.profiles.size())
        return nullptr;
    return &m_config.profiles[i];
}

void MainWindow::openSettings()
{
    SettingsDialog dlg(m_config, this);
    if (dlg.exec() != QDialog::Accepted)
        return;
    const QString oldDir = m_config.sessionsDir;
    m_config = dlg.config();
    m_config.save();
    populateProfiles();
    m_current->profile = m_config.activeProfile;
    fetchContextSize();
    updateContextLabel();
    if (m_config.sessionsDir != oldDir) {
        stopAllStreams();
        m_outcomes.clear();
        loadSessions();
    }
}

// ---------------------------------------------------------------------------
// Sending / streaming

bool MainWindow::eventFilter(QObject *obj, QEvent *e)
{
    if (obj == m_input && e->type() == QEvent::KeyPress) {
        auto *ke = static_cast<QKeyEvent *>(e);
        if ((ke->key() == Qt::Key_Return || ke->key() == Qt::Key_Enter)
            && (ke->modifiers() & Qt::ControlModifier)) {
            return true; // m_sendAction sends; while it is disabled the key does nothing
        }
    }
    return QMainWindow::eventFilter(obj, e);
}

void MainWindow::onSend()
{
    if (isBusy()) {
        stopStream(m_current.get());
        return;
    }
    const QString text = m_input->toPlainText();
    if (text.trimmed().isEmpty()) {
        // Empty input with a trailing unanswered user message: (re)send it.
        if (!m_current->messages.isEmpty() && m_current->messages.last().role == QLatin1String("user"))
            startRequest();
        return;
    }
    Message m;
    m.role = QStringLiteral("user");
    m.content = text;
    if (m_current->messages.isEmpty() && m_current->title == Session::defaultTitle())
        m_current->title = Session::titleFor(text);
    m_current->messages.append(m);
    m_chat->appendMessage(m);
    m_chat->scrollToBottom();
    m_input->clear();
    saveSession(*m_current);
    refreshSessionList();
    startRequest();
}

MainWindow::Stream *MainWindow::streamOf(const Session *s)
{
    const auto it = m_streams.find(s);
    return it == m_streams.end() ? nullptr : &it->second;
}

void MainWindow::stopStream(const Session *s)
{
    if (Stream *st = streamOf(s)) {
        if (st->client->isRunning())
            st->client->stop(); // calls onDone(), which removes the stream
        else // waiting to continue
            onDone(s, true, QString(), false);
    }
}

void MainWindow::stopAllStreams()
{
    std::vector<const Session *> running;
    for (const auto &e : m_streams)
        running.push_back(e.first);
    for (const Session *s : running)
        stopStream(s);
}

void MainWindow::startRequest(bool continueLast)
{
    clearError();
    const Profile *p = currentProfile();
    if (!p) {
        showError(tr("No profile configured. Open Settings and add one."), true);
        return;
    }
    const Session *s = m_current.get();
    auto *client = new ChatClient(this);
    connect(client, &ChatClient::contentDelta, this, [this, s](const QString &t) { onDelta(s, QString(), t); });
    connect(client, &ChatClient::reasoningDelta, this, [this, s](const QString &t) { onDelta(s, t, QString()); });
    connect(client, &ChatClient::usageReceived, this, [this, s](const QJsonObject &total, const QJsonObject &last) {
        Stream *st = streamOf(s);
        if (!st)
            return;
        Message &m = st->session->messages[st->index];
        m.usage = total;
        m.contextTokens = qint64(last.value(QStringLiteral("prompt_tokens")).toDouble()
                                 + last.value(QStringLiteral("completion_tokens")).toDouble());
        // Some servers report this with every token.
        if (st->session == m_current && (!m_contextShown.isValid() || m_contextShown.elapsed() > 250))
            updateContextLabel();
    });
    connect(client, &ChatClient::done, this, [this, s](bool stopped, const QString &error, bool canResume) {
        onDone(s, stopped, error, canResume);
    });
    QString err;
    if (!client->start(*p, m_current->messages, &err)) {
        delete client;
        showError(err, true);
        return;
    }
    m_current->profile = p->name;
    fetchContextSize();
    m_outcomes.erase(s);
    if (!continueLast) {
        Message a;
        a.role = QStringLiteral("assistant");
        a.model = p->model.isEmpty() ? p->name : p->model;
        m_current->messages.append(a);
        m_chat->appendMessage(a);
    }
    Stream &st = m_streams[s];
    const Message &last = m_current->messages.last();
    st = Stream{client, m_current, int(m_current->messages.size()) - 1, QString(), *p,
                last.reasoning.size() + last.content.size(), 0};
    m_chat->updateMessage(st.index, m_current->messages[st.index], true);
    m_chat->scrollToBottom();
    setStreamStatus(st, tr("Waiting for %1…").arg(p->name));
    setBusy(true);
    refreshSessionList();
}

void MainWindow::setStreamStatus(Stream &st, const QString &text)
{
    st.status = text;
    if (st.session == m_current)
        m_status->setText(text);
}

void MainWindow::onDelta(const Session *s, const QString &reasoning, const QString &content)
{
    Stream *st = streamOf(s);
    if (!st)
        return;
    Message &m = st->session->messages[st->index];
    m.reasoning += reasoning;
    m.content += content;
    if (st->session == m_current)
        m_chat->updateMessage(st->index, m, true);
    setStreamStatus(*st, content.isEmpty() ? tr("Thinking…") : tr("Writing…"));
}

void MainWindow::resume(const Session *s, const ChatClient *client)
{
    Stream *st = streamOf(s);
    if (!st || st->client != client)
        return; // stopped in the meantime
    QString err;
    if (!st->client->start(st->profile, st->session->messages, &err))
        onDone(s, false, err, false);
}

void MainWindow::onDone(const Session *key, bool stopped, QString error, bool canResume)
{
    const auto it = m_streams.find(key);
    if (it == m_streams.end())
        return;
    if (canResume && it->second.profile.autoContinue) {
        // Go on as long as new text arrives, give up after three requests without any.
        Stream &r = it->second;
        const Message &m = r.session->messages[r.index];
        const qint64 length = m.reasoning.size() + m.content.size();
        r.fruitless = length > r.lengthBefore ? 0 : r.fruitless + 1;
        r.lengthBefore = length;
        if (length > 0 && r.fruitless < 3) {
            saveSession(*r.session);
            setStreamStatus(r, tr("Answer interrupted, continuing…"));
            const ChatClient *client = r.client;
            QTimer::singleShot(1000 << r.fruitless, r.client, [this, key, client] { resume(key, client); });
            return;
        }
        if (length > 0)
            error += tr("\nGave up after 3 attempts in a row without new text.");
    }
    const Stream st = it->second;
    m_streams.erase(it);
    st.client->deleteLater(); // it is still emitting this signal
    const SessionPtr s = st.session;
    const bool visible = (s == m_current);
    const Message m = s->messages[st.index];
    const bool empty = m.content.isEmpty() && m.reasoning.isEmpty();
    if (canResume && !empty && !st.profile.autoContinue)
        error += tr("\n\nTo continue automatically in such cases, consider turning on "
                    "\"Keep continuing incomplete answers\" for this profile in the settings.");
    if (visible)
        setBusy(false);
    if (empty) {
        s->messages.removeAt(st.index);
        if (visible)
            m_chat->setMessages(s->messages);
    } else if (visible) {
        m_chat->updateMessage(st.index, m, false);
    }
    saveSession(*s);
    refreshSessionList();

    Outcome o;
    o.error = error;
    o.status = stopped ? tr("Stopped.") : (error.isEmpty() ? QString() : empty ? tr("Failed.") : tr("Incomplete."));
    if (!empty && !m.usage.isEmpty())
        o.status += (o.status.isEmpty() ? QString() : QStringLiteral(" ")) + usageText(m.usage);
    m_outcomes[key] = o;
    if (visible) {
        if (!error.isEmpty())
            showError(error, true);
        m_status->setText(o.status);
        updateContextLabel();
    }
}

static QString modelKey(const Profile &p)
{
    return p.baseUrl.trimmed() + QLatin1Char('\n') + p.model.trimmed();
}

// Asks the server once per model how many tokens fit into its context.
void MainWindow::fetchContextSize()
{
    const Profile *p = currentProfile();
    if (!p || !ChatClient::checkBaseUrl(*p).isEmpty() || m_contextSizes.count(modelKey(*p)))
        return;
    const QString key = modelKey(*p);
    const QString model = p->model.trimmed();
    m_contextSizes[key] = 0;
    QNetworkReply *r = ChatClient::requestModels(&m_nam, *p);
    connect(r, &QNetworkReply::finished, this, [this, r, key, model] {
        r->deleteLater();
        if (r->error() == QNetworkReply::NoError)
            m_contextSizes[key] = ChatClient::parseContextSize(r->readAll(), model);
        else
            m_contextSizes.erase(key); // try again with the next question
        updateContextLabel();
    });
}

void MainWindow::updateContextLabel()
{
    m_contextShown.start();
    qint64 used = 0;
    for (const Message &m : m_current->messages)
        if (m.contextTokens > 0)
            used = m.contextTokens;
    const Profile *p = currentProfile();
    const auto it = p ? m_contextSizes.find(modelKey(*p)) : m_contextSizes.end();
    const qint64 size = it == m_contextSizes.end() ? 0 : it->second;
    const QLocale l;
    QString text;
    if (used > 0 && size > 0)
        text = tr("Context: %1 of %2 tokens (%3%)").arg(l.toString(used), l.toString(size)).arg(used * 100 / size);
    else if (used > 0)
        text = tr("Context: %1 tokens").arg(l.toString(used));
    m_context->setText(text);
}

QString MainWindow::usageText(const QJsonObject &u)
{
    const auto num = [](const QJsonValue &v) { return QString::number(qint64(v.toDouble())); };
    QString s = tr("Tokens: prompt %1").arg(num(u.value(QStringLiteral("prompt_tokens"))));
    const QJsonValue cached =
        u.value(QStringLiteral("prompt_tokens_details")).toObject().value(QStringLiteral("cached_tokens"));
    if (!cached.isUndefined() && !cached.isNull())
        s += tr(" (cached %1)").arg(num(cached));
    s += tr(", completion %1").arg(num(u.value(QStringLiteral("completion_tokens"))));
    const QJsonValue reasoning =
        u.value(QStringLiteral("completion_tokens_details")).toObject().value(QStringLiteral("reasoning_tokens"));
    if (!reasoning.isUndefined() && !reasoning.isNull())
        s += tr(" (reasoning %1)").arg(num(reasoning));
    return s;
}

void MainWindow::setBusy(bool busy)
{
    m_stopAction->setEnabled(busy);
    m_sendAction->setEnabled(!busy);
    m_sendBtn->setText(busy ? tr("Stop") : tr("Send"));
    m_sendBtn->setToolTip(busy ? tr("Stop generating (Esc)") : tr("Send (Ctrl+Enter)"));
    m_chat->setBusy(busy);
}

// ---------------------------------------------------------------------------
// Message actions

void MainWindow::onEditSaved(int index, const QString &text)
{
    if (index < 0 || index >= m_current->messages.size())
        return;
    Message &m = m_current->messages[index];
    m.content = text;
    m_chat->updateMessage(index, m, false);
    saveSession(*m_current);
    refreshSessionList();
}

void MainWindow::onDeleteMessage(int index)
{
    if (isBusy() || index < 0 || index >= m_current->messages.size())
        return;
    if (QMessageBox::question(this, tr("Delete message"), tr("Delete this message?")) != QMessageBox::Yes)
        return;
    m_current->messages.removeAt(index);
    m_recoverBtn->hide();
    m_chat->setMessages(m_current->messages);
    updateContextLabel();
    saveSession(*m_current);
    refreshSessionList();
}

void MainWindow::onRegenerate(int index)
{
    if (isBusy() || index < 0 || index >= m_current->messages.size())
        return;
    int u = index;
    while (u >= 0 && m_current->messages[u].role != QLatin1String("user"))
        --u;
    if (u < 0)
        return;
    const int later = int(m_current->messages.size()) - u - 1;
    if (later > 0
        && QMessageBox::question(this, tr("Regenerate"),
                                 tr("This replaces the %n message(s) after the question. Continue?",
                                    nullptr, later))
               != QMessageBox::Yes)
        return;
    while (m_current->messages.size() > u + 1)
        m_current->messages.removeLast();
    m_chat->setMessages(m_current->messages);
    saveSession(*m_current);
    startRequest();
}

void MainWindow::onContinue(int index)
{
    if (isBusy())
        return;
    if (index == m_current->messages.size() - 1 && canContinue())
        startRequest(true);
    else
        showError(tr("Only the last message of a chat can be continued."));
}

bool MainWindow::canContinue()
{
    if (isBusy() || m_current->messages.isEmpty())
        return false;
    const Message &m = m_current->messages.last();
    return m.role == QLatin1String("assistant") && !(m.content.isEmpty() && m.reasoning.isEmpty());
}

// ---------------------------------------------------------------------------

bool MainWindow::canRetry()
{
    return !isBusy() && !m_current->messages.isEmpty()
           && m_current->messages.last().role == QLatin1String("user");
}

// offerRecovery: the error is about the last answer, show a button to continue or repeat it.
void MainWindow::showError(const QString &text, bool offerRecovery)
{
    m_error->setText(text);
    if (canContinue()) {
        m_recoverBtn->setText(tr("Continue answer"));
        m_recoverBtn->setToolTip(tr("Send the text so far back and let the model carry on.\n"
                                    "Needs a server that supports this, such as vLLM. Others may start over."));
    } else {
        m_recoverBtn->setText(tr("Try again"));
        m_recoverBtn->setToolTip(tr("Send the last question again."));
    }
    m_recoverBtn->setVisible(offerRecovery && (canContinue() || canRetry()));
    m_errorBox->show();
}

void MainWindow::clearError()
{
    m_error->clear();
    m_errorBox->hide();
}

void MainWindow::closeEvent(QCloseEvent *e)
{
    stopAllStreams(); // saves the partial answers
    QSettings s(AppConfig::configFilePath(), QSettings::IniFormat);
    s.setValue(QStringLiteral("window/geometry"), saveGeometry());
    if (auto *ms = findChild<QSplitter *>(QStringLiteral("mainSplit")))
        s.setValue(QStringLiteral("window/mainSplit"), ms->saveState());
    if (auto *rs = findChild<QSplitter *>(QStringLiteral("rightSplit")))
        s.setValue(QStringLiteral("window/rightSplit"), rs->saveState());
    e->accept();
}
