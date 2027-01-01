// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_CHATCLIENT_H
#define LLM_PENPAL_CHATCLIENT_H

#include "config.h"
#include "session.h"

#include <QByteArray>
#include <QElapsedTimer>
#include <QJsonObject>
#include <QNetworkAccessManager>
#include <QObject>
#include <QPointer>

class QNetworkReply;

// Streams one OpenAI-compatible /chat/completions request at a time.
class ChatClient : public QObject {
    Q_OBJECT
public:
    explicit ChatClient(QObject *parent = nullptr);

    // If the history ends with an assistant message, that answer is continued.
    // Returns false (and sets *error) if the request could not be built.
    bool start(const Profile &profile, const QList<Message> &history, QString *error);
    void stop();
    bool isRunning() const { return !m_reply.isNull(); }

    // Error message if the base URL cannot be used, otherwise empty.
    static QString checkBaseUrl(const Profile &profile);
    // GET {base}/models. Caller owns the reply.
    static QNetworkReply *requestModels(QNetworkAccessManager *nam, const Profile &profile);
    static QStringList parseModelList(const QByteArray &body);
    // Context size of a model in tokens, 0 if the server does not report it.
    static qint64 parseContextSize(const QByteArray &body, const QString &model);
    // Human-readable error including the raw server response.
    static QString describeError(QNetworkReply *reply, const QByteArray &body);

signals:
    void contentDelta(const QString &text);
    void reasoningDelta(const QString &text);
    // total: all requests that produced this answer. last: only the current one.
    void usageReceived(const QJsonObject &total, const QJsonObject &last);
    // Always emitted exactly once per successful start(). error is empty on success.
    // canResume: the answer is incomplete and another request may get further.
    void done(bool stopped, const QString &error, bool canResume);

private:
    void onReadyRead();
    void onFinished();
    void processSseLine(QByteArray line);
    void processPlainBody(const QByteArray &body);
    QString describeInterruption(QNetworkReply *reply) const;

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_reply;
    bool m_isContinuation = false;
    QJsonObject m_earlierUsage; // of the requests that produced the text so far
    QByteArray m_lineBuf;
    QByteArray m_rawBody; // non-SSE or error responses
    bool m_sse = false;
    bool m_headerChecked = false;
    bool m_stopped = false;
    bool m_complete = false; // saw [DONE] or a finish_reason
    bool m_tokenLimit = false; // finish_reason was "length"
    QElapsedTimer m_sinceStart;
    QElapsedTimer m_sinceData;
    QString m_streamError;
};

#endif // LLM_PENPAL_CHATCLIENT_H
