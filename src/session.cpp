// SPDX-License-Identifier: GPL-3.0-or-later
#include "session.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QSaveFile>
#include <QUuid>

QJsonObject Message::toJson() const
{
    QJsonObject o;
    o[QStringLiteral("role")] = role;
    o[QStringLiteral("content")] = content;
    if (!reasoning.isEmpty())
        o[QStringLiteral("reasoning")] = reasoning;
    if (!model.isEmpty())
        o[QStringLiteral("model")] = model;
    if (!usage.isEmpty())
        o[QStringLiteral("usage")] = usage;
    if (contextTokens > 0)
        o[QStringLiteral("context_tokens")] = contextTokens;
    return o;
}

Message Message::fromJson(const QJsonObject &o)
{
    Message m;
    m.role = o.value(QStringLiteral("role")).toString();
    m.content = o.value(QStringLiteral("content")).toString();
    m.reasoning = o.value(QStringLiteral("reasoning")).toString();
    m.model = o.value(QStringLiteral("model")).toString();
    m.usage = o.value(QStringLiteral("usage")).toObject();
    m.contextTokens = qint64(o.value(QStringLiteral("context_tokens")).toDouble());
    return m;
}

SessionPtr Session::create()
{
    auto s = std::make_shared<Session>();
    s->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
    s->created = QDateTime::currentDateTime();
    s->updated = s->created;
    s->title = defaultTitle();
    return s;
}

SessionPtr Session::copyOf(const Session &other)
{
    SessionPtr s = create();
    s->messages = other.messages;
    // The copy of a chat that is waiting for an answer ends with the question.
    if (!s->messages.isEmpty() && s->messages.last().role == QLatin1String("assistant")
        && s->messages.last().content.isEmpty() && s->messages.last().reasoning.isEmpty())
        s->messages.removeLast();
    s->title = other.title;
    s->profile = other.profile;
    if (!s->messages.isEmpty())
        s->title += QStringLiteral(" (copy)");
    return s;
}

QString Session::defaultTitle()
{
    return QStringLiteral("New chat");
}

QString Session::titleFor(const QString &question)
{
    const QStringList words = question.simplified().split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (words.isEmpty())
        return defaultTitle();
    const int maxWords = 6;
    QString t = words.mid(0, maxWords).join(QLatin1Char(' '));
    bool cut = words.size() > maxWords;
    if (t.size() > 60) {
        t = t.left(60).trimmed();
        cut = true;
    }
    return cut ? t + QChar(0x2026) : t;
}

SessionStore::SessionStore(const QString &dir) : m_dir(dir) {}

std::vector<SessionPtr> SessionStore::loadAll(QStringList *errors) const
{
    std::vector<SessionPtr> result;
    QDir d(m_dir);
    const QStringList files = d.entryList({QStringLiteral("*.json")}, QDir::Files);
    for (const QString &name : files) {
        const QString path = d.absoluteFilePath(name);
        QFile f(path);
        if (!f.open(QIODevice::ReadOnly)) {
            if (errors)
                errors->append(path + QStringLiteral(": ") + f.errorString());
            continue;
        }
        QJsonParseError pe;
        const QJsonDocument doc = QJsonDocument::fromJson(f.readAll(), &pe);
        if (!doc.isObject()) {
            if (errors)
                errors->append(path + QStringLiteral(": ") + pe.errorString());
            continue;
        }
        const QJsonObject o = doc.object();
        auto s = std::make_shared<Session>();
        s->filePath = path;
        s->id = o.value(QStringLiteral("id")).toString();
        if (s->id.isEmpty())
            s->id = QUuid::createUuid().toString(QUuid::WithoutBraces);
        s->title = o.value(QStringLiteral("title")).toString(Session::defaultTitle());
        s->profile = o.value(QStringLiteral("profile")).toString();
        s->created = QDateTime::fromString(o.value(QStringLiteral("created")).toString(), Qt::ISODate);
        s->updated = QDateTime::fromString(o.value(QStringLiteral("updated")).toString(), Qt::ISODate);
        if (!s->created.isValid())
            s->created = QFileInfo(path).birthTime().isValid() ? QFileInfo(path).birthTime()
                                                                : QFileInfo(path).lastModified();
        if (!s->updated.isValid())
            s->updated = QFileInfo(path).lastModified();
        for (const QJsonValue &v : o.value(QStringLiteral("messages")).toArray())
            s->messages.append(Message::fromJson(v.toObject()));
        result.push_back(s);
    }
    return result;
}

bool SessionStore::save(Session &s, QString *error) const
{
    if (!QDir().mkpath(m_dir)) {
        if (error)
            *error = QCoreApplication::translate("SessionStore", "Cannot create directory %1").arg(m_dir);
        return false;
    }
    if (s.filePath.isEmpty()) {
        s.filePath = QDir(m_dir).absoluteFilePath(s.created.toString(QStringLiteral("yyyyMMdd-HHmmss"))
                                                  + QLatin1Char('-') + s.id.left(8)
                                                  + QStringLiteral(".json"));
    }
    QJsonArray msgs;
    for (const Message &m : s.messages)
        msgs.append(m.toJson());
    QJsonObject o;
    o[QStringLiteral("format")] = QStringLiteral("llm-penpal-session");
    o[QStringLiteral("version")] = 1;
    o[QStringLiteral("id")] = s.id;
    o[QStringLiteral("title")] = s.title;
    o[QStringLiteral("profile")] = s.profile;
    o[QStringLiteral("created")] = s.created.toString(Qt::ISODateWithMs);
    o[QStringLiteral("updated")] = s.updated.toString(Qt::ISODateWithMs);
    o[QStringLiteral("messages")] = msgs;

    QSaveFile f(s.filePath);
    if (!f.open(QIODevice::WriteOnly)) {
        if (error)
            *error = s.filePath + QStringLiteral(": ") + f.errorString();
        return false;
    }
    f.setPermissions(QFile::ReadOwner | QFile::WriteOwner); // chats are private
    f.write(QJsonDocument(o).toJson(QJsonDocument::Indented));
    if (!f.commit()) {
        if (error)
            *error = s.filePath + QStringLiteral(": ") + f.errorString();
        return false;
    }
    return true;
}

bool SessionStore::remove(const Session &s) const
{
    return s.filePath.isEmpty() || QFile::remove(s.filePath);
}
