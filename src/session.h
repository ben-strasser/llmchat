// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_SESSION_H
#define LLM_PENPAL_SESSION_H

#include <QDateTime>
#include <QJsonObject>
#include <QList>
#include <QString>

#include <memory>
#include <vector>

struct Message {
    QString role;      // "user" or "assistant"
    QString content;   // markdown (assistant) or plain text (user)
    QString reasoning; // thinking tokens (assistant only)
    QString model;     // which model/profile produced it (assistant only)
    QJsonObject usage; // usage reported by the server, summed over all requests for this answer
    qint64 contextTokens = 0; // prompt + answer of the last request, 0 = unknown

    QJsonObject toJson() const;
    static Message fromJson(const QJsonObject &o);
};

struct Session {
    QString id;
    QString filePath; // empty until first saved
    QDateTime created;
    QDateTime updated;
    QString title;    // never empty
    QString profile;  // name of the profile selected in this chat
    QList<Message> messages;

    static std::shared_ptr<Session> create();
    static std::shared_ptr<Session> copyOf(const Session &other);
    static QString defaultTitle();                 // for chats without a message
    static QString titleFor(const QString &question); // the first few words
};

using SessionPtr = std::shared_ptr<Session>;

class SessionStore {
public:
    explicit SessionStore(const QString &dir);
    QString dir() const { return m_dir; }

    std::vector<SessionPtr> loadAll(QStringList *errors) const;
    bool save(Session &s, QString *error) const;
    bool remove(const Session &s) const;

private:
    QString m_dir;
};

#endif // LLM_PENPAL_SESSION_H
