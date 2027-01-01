// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_MAINWINDOW_H
#define LLM_PENPAL_MAINWINDOW_H

#include "chatclient.h"
#include "config.h"
#include "session.h"

#include <QElapsedTimer>
#include <QMainWindow>
#include <QNetworkAccessManager>

#include <map>
#include <memory>
#include <vector>

class ChatView;
class QAction;
class QComboBox;
class QLabel;
class QListWidget;
class QPlainTextEdit;
class QPushButton;

class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);

protected:
    void closeEvent(QCloseEvent *e) override;
    bool eventFilter(QObject *obj, QEvent *e) override;

private:
    void createMenus();
    void loadSessions();
    void refreshSessionList();
    void selectSession(SessionPtr s); // by value: callers may pass an element of m_sessions
    void newChat();
    void duplicateSession(SessionPtr s);
    void addSession(SessionPtr s);
    void showLatest();
    void deleteSession(SessionPtr s);
    void renameSession(SessionPtr s);
    void saveSession(Session &s, bool changed = true);
    void selectProfileOf(const Session &s);
    void populateProfiles();
    const Profile *currentProfile() const;

    void onSend();
    void startRequest(bool continueLast = false);
    // A running answer. Each chat can have one, independent of which chat is shown.
    struct Stream {
        ChatClient *client;
        SessionPtr session;
        int index; // of the message being written
        QString status;
        Profile profile;
        qint64 lengthBefore; // of the text when the current request was sent
        int fruitless;       // requests in a row that brought no new text
    };
    Stream *streamOf(const Session *s);
    bool isBusy() { return streamOf(m_current.get()) != nullptr; }
    void stopStream(const Session *s);
    void stopAllStreams();
    void onDelta(const Session *s, const QString &reasoning, const QString &content);
    void setStreamStatus(Stream &st, const QString &text);
    void onDone(const Session *s, bool stopped, QString error, bool canResume);
    void resume(const Session *s, const ChatClient *client);
    void fetchContextSize();
    void updateContextLabel();
    void setBusy(bool busy);

    void onEditSaved(int index, const QString &text);
    void onDeleteMessage(int index);
    void onRegenerate(int index);
    void onContinue(int index);
    void openSettings();

    void showError(const QString &text, bool offerRecovery = false);
    bool canContinue(); // the last message is an answer with some text
    bool canRetry();    // the last message is a question without an answer
    void clearError();
    static QString usageText(const QJsonObject &u);

    AppConfig m_config;
    std::unique_ptr<SessionStore> m_store;
    std::vector<SessionPtr> m_sessions;
    SessionPtr m_current;

    std::map<const Session *, Stream> m_streams;
    // How the last answer of a chat ended, shown when the chat is opened again.
    struct Outcome {
        QString status;
        QString error;
    };
    std::map<const Session *, Outcome> m_outcomes;

    QListWidget *m_sessionList;
    ChatView *m_chat;
    QPlainTextEdit *m_input;
    QPushButton *m_sendBtn;
    QComboBox *m_profileCombo;
    QLabel *m_status;
    QLabel *m_context;
    QElapsedTimer m_contextShown;
    QAction *m_sendAction;
    QAction *m_stopAction;
    QNetworkAccessManager m_nam;
    std::map<QString, qint64> m_contextSizes; // by server and model
    QLabel *m_error;
    QPushButton *m_recoverBtn;
    QWidget *m_errorBox;
};

#endif // LLM_PENPAL_MAINWINDOW_H
