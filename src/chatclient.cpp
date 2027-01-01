// SPDX-License-Identifier: GPL-3.0-or-later
#include "chatclient.h"

#include <QHostAddress>
#include <QJsonArray>
#include <QJsonDocument>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRegularExpression>
#include <QUrl>

#include <algorithm>

static const int kTimeoutMs = 300000;

static QUrl apiUrl(const Profile &p, const QString &path)
{
    QString base = p.baseUrl.trimmed();
    while (base.endsWith(QLatin1Char('/')))
        base.chop(1);
    return QUrl(base + path);
}

static QNetworkRequest makeRequest(const Profile &p, const QString &path)
{
    QNetworkRequest req(apiUrl(p, path));
    req.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("llm-penpal/" LLM_PENPAL_VERSION));
    const QString key = p.resolvedApiKey();
    if (!key.isEmpty())
        req.setRawHeader("Authorization", "Bearer " + key.toUtf8());
    // Reasoning models can be silent for a while; the timeout resets on every received byte.
    req.setTransferTimeout(kTimeoutMs);
    // HTTP/2 brings no benefit for one request at a time, and with it Qt does not
    // report why a server shuts down a connection in the middle of an answer.
    req.setAttribute(QNetworkRequest::Http2AllowedAttribute, false);
    return req;
}

ChatClient::ChatClient(QObject *parent) : QObject(parent) {}

QString ChatClient::checkBaseUrl(const Profile &p)
{
    const QString base = p.baseUrl.trimmed();
    if (base.isEmpty())
        return tr("The profile \"%1\" has no base URL. Enter one in the settings.").arg(p.name);
    const QUrl url(base);
    const bool http = url.scheme() == QLatin1String("http") || url.scheme() == QLatin1String("https");
    if (http && url.isValid() && !url.host().isEmpty())
        return QString();
    QString msg = tr("The base URL of the profile \"%1\" is not valid:\n%2").arg(p.name, base);
    if (http && base.contains(QLatin1String("://")))
        return msg; // something else is wrong
    msg += tr("\n\nIt has to start with http:// or https://.");
    // Remove a mistyped beginning such as "htps://" or "http:/".
    static const QRegularExpression start(QStringLiteral("^(https?:/*|[A-Za-z]*:/+|[A-Za-z]*//+|/)"),
                                          QRegularExpression::CaseInsensitiveOption);
    const QString rest = QString(base).remove(start);
    const QString host = QUrl(QStringLiteral("http://") + rest).host();
    if (!host.isEmpty()) {
        // Servers on the own computer or network rarely use https.
        const bool local = !host.contains(QLatin1Char('.')) || !QHostAddress(host).isNull();
        msg += tr(" Try this base URL:\n%1%2")
                   .arg(local ? QStringLiteral("http://") : QStringLiteral("https://"), rest);
    }
    return msg;
}

bool ChatClient::start(const Profile &p, const QList<Message> &history, QString *error)
{
    if (isRunning()) {
        *error = tr("A request is already running.");
        return false;
    }
    *error = checkBaseUrl(p);
    if (!error->isEmpty())
        return false;

    // An unfinished answer at the end is not history, it is appended below.
    QList<Message> earlier = history;
    Message partial;
    if (!earlier.isEmpty() && earlier.last().role == QLatin1String("assistant"))
        partial = earlier.takeLast();

    QJsonArray msgs;
    if (!p.systemPrompt.trimmed().isEmpty())
        msgs.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("system")},
                                {QStringLiteral("content"), p.systemPrompt}});
    for (const Message &m : earlier) {
        if (m.role != QLatin1String("user") && m.role != QLatin1String("assistant"))
            continue;
        if (m.role == QLatin1String("assistant") && m.content.isEmpty())
            continue;
        QJsonObject msg{{QStringLiteral("role"), m.role}, {QStringLiteral("content"), m.content}};
        if (p.sendThinking && !m.reasoning.isEmpty())
            msg[QStringLiteral("reasoning")] = m.reasoning; // the name vLLM uses
        msgs.append(msg);
    }
    m_isContinuation = !partial.reasoning.isEmpty() || !partial.content.isEmpty();
    m_earlierUsage = partial.usage;

    QJsonObject body;
    if (m_isContinuation) {
        QString text = partial.content;
        if (!partial.reasoning.isEmpty())
            text = QStringLiteral("<think>") + partial.reasoning
                   + (partial.content.isEmpty() ? QString() : QStringLiteral("</think>") + partial.content);
        msgs.append(QJsonObject{{QStringLiteral("role"), QStringLiteral("assistant")},
                                {QStringLiteral("content"), text}});
        // Not part of the OpenAI API. Known to work with vLLM.
        body[QStringLiteral("continue_final_message")] = true;
        body[QStringLiteral("add_generation_prompt")] = false;
    }
    if (!p.model.trimmed().isEmpty())
        body[QStringLiteral("model")] = p.model.trimmed();
    body[QStringLiteral("messages")] = msgs;
    body[QStringLiteral("stream")] = true;
    if (!p.reasoningEffort.trimmed().isEmpty())
        body[QStringLiteral("reasoning_effort")] = p.reasoningEffort.trimmed();
    if (p.streamUsage)
        body[QStringLiteral("stream_options")] =
            QJsonObject{{QStringLiteral("include_usage"), true}};

    QNetworkRequest req = makeRequest(p, QStringLiteral("/chat/completions"));
    req.setHeader(QNetworkRequest::ContentTypeHeader, QStringLiteral("application/json"));
    req.setRawHeader("Accept", "text/event-stream, application/json");

    m_lineBuf.clear();
    m_rawBody.clear();
    m_sse = false;
    m_headerChecked = false;
    m_stopped = false;
    m_complete = false;
    m_tokenLimit = false;
    m_streamError.clear();
    m_sinceStart.start();
    m_sinceData.start();

    m_reply = m_nam.post(req, QJsonDocument(body).toJson(QJsonDocument::Compact));
    connect(m_reply, &QNetworkReply::readyRead, this, &ChatClient::onReadyRead);
    connect(m_reply, &QNetworkReply::finished, this, &ChatClient::onFinished);
    return true;
}

static QJsonObject sumNumbers(QJsonObject a, const QJsonObject &b)
{
    for (auto it = b.begin(); it != b.end(); ++it) {
        const QJsonValue old = a.value(it.key());
        if (it->isObject())
            a[it.key()] = sumNumbers(old.toObject(), it->toObject());
        else if (it->isDouble())
            a[it.key()] = old.toDouble() + it->toDouble();
        else if (!a.contains(it.key()))
            a[it.key()] = *it;
    }
    return a;
}

void ChatClient::stop()
{
    if (!m_reply)
        return;
    m_stopped = true;
    m_reply->abort(); // emits finished()
}

void ChatClient::onReadyRead()
{
    if (!m_reply || !m_reply->isOpen()) // closed after a timeout
        return;
    if (!m_headerChecked) {
        m_headerChecked = true;
        const int status = m_reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QString ct = m_reply->header(QNetworkRequest::ContentTypeHeader).toString();
        m_sse = status < 400 && ct.contains(QLatin1String("event-stream"), Qt::CaseInsensitive);
    }
    const QByteArray data = m_reply->readAll();
    if (!data.isEmpty())
        m_sinceData.restart();
    if (!m_sse) {
        m_rawBody += data;
        return;
    }
    m_lineBuf += data;
    int nl;
    while ((nl = int(m_lineBuf.indexOf('\n'))) >= 0) {
        const QByteArray line = m_lineBuf.left(nl);
        m_lineBuf.remove(0, nl + 1);
        processSseLine(line);
    }
}

void ChatClient::processSseLine(QByteArray line)
{
    if (line.endsWith('\r'))
        line.chop(1);
    if (!line.startsWith("data:"))
        return; // comments, "event:", "id:", blank separators
    const QByteArray payload = line.mid(5).trimmed();
    if (payload == "[DONE]")
        m_complete = true;
    if (payload.isEmpty() || payload == "[DONE]")
        return;
    const QJsonDocument doc = QJsonDocument::fromJson(payload);
    if (!doc.isObject())
        return;
    const QJsonObject o = doc.object();

    if (o.contains(QStringLiteral("error"))) {
        m_streamError = tr("Server reported an error during streaming:\n")
                        + QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented));
        return;
    }
    const QJsonArray choices = o.value(QStringLiteral("choices")).toArray();
    if (!choices.isEmpty()) {
        const QJsonObject choice = choices.at(0).toObject();
        const QString finish = choice.value(QStringLiteral("finish_reason")).toString();
        if (!finish.isEmpty())
            m_complete = true;
        if (finish == QLatin1String("length"))
            m_tokenLimit = true;
        const QJsonObject delta = choice.value(QStringLiteral("delta")).toObject();
        // Different servers use different field names for the thinking tokens.
        QString r = delta.value(QStringLiteral("reasoning_content")).toString();
        if (r.isEmpty())
            r = delta.value(QStringLiteral("reasoning")).toString();
        if (!r.isEmpty())
            emit reasoningDelta(r);
        const QString c = delta.value(QStringLiteral("content")).toString();
        if (!c.isEmpty())
            emit contentDelta(c);
    }
    const QJsonValue usage = o.value(QStringLiteral("usage"));
    if (usage.isObject()) // the sum matters because each request is billed
        emit usageReceived(sumNumbers(m_earlierUsage, usage.toObject()), usage.toObject());
}

// The server ignored "stream": true and sent a normal JSON response.
void ChatClient::processPlainBody(const QByteArray &body)
{
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    if (!doc.isObject()) {
        m_streamError = tr("Unexpected response from server:\n") + QString::fromUtf8(body);
        return;
    }
    const QJsonObject o = doc.object();
    if (o.contains(QStringLiteral("error"))) {
        m_streamError = QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Indented));
        return;
    }
    const QJsonArray choices = o.value(QStringLiteral("choices")).toArray();
    if (!choices.isEmpty()) {
        const QJsonObject choice = choices.at(0).toObject();
        if (choice.value(QStringLiteral("finish_reason")).toString() == QLatin1String("length"))
            m_tokenLimit = true;
        const QJsonObject msg = choice.value(QStringLiteral("message")).toObject();
        QString r = msg.value(QStringLiteral("reasoning_content")).toString();
        if (r.isEmpty())
            r = msg.value(QStringLiteral("reasoning")).toString();
        if (!r.isEmpty())
            emit reasoningDelta(r);
        const QString c = msg.value(QStringLiteral("content")).toString();
        if (!c.isEmpty())
            emit contentDelta(c);
    }
    const QJsonValue usage = o.value(QStringLiteral("usage"));
    if (usage.isObject())
        emit usageReceived(sumNumbers(m_earlierUsage, usage.toObject()), usage.toObject());
}

void ChatClient::onFinished()
{
    QNetworkReply *r = m_reply.data();
    if (!r)
        return;
    if (!m_stopped)
        onReadyRead(); // drain whatever is left
    m_reply.clear();
    r->deleteLater();

    if (m_stopped) {
        emit done(true, QString(), false);
        return;
    }

    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    bool canResume = false;
    if (m_sse) {
        if (!m_lineBuf.isEmpty())
            processSseLine(m_lineBuf);
        m_lineBuf.clear();
        // A connection that breaks after the complete answer arrived is harmless.
        if (!m_complete && m_streamError.isEmpty())
            m_streamError = describeInterruption(r);
        // Not after a clean end: a server that never marks the end would be asked forever.
        canResume = !m_streamError.isEmpty() && r->error() != QNetworkReply::NoError;
    } else if (r->error() != QNetworkReply::NoError || status >= 400) {
        m_streamError = describeError(r, m_rawBody);
        const bool refused = status >= 400 && status < 500 && status != 408 && status != 429;
        canResume = m_isContinuation && !refused;
        if (m_isContinuation && refused)
            m_streamError = tr(
                "The server refused to continue the answer. The text so far was kept.\n"
                "Either it does not support this (vLLM does) or the chat no longer fits into the model's context. "
                "Use \"Regenerate\" to start over.\n\n") + m_streamError;
    } else {
        processPlainBody(m_rawBody);
    }
    if (m_tokenLimit && m_streamError.isEmpty()) {
        canResume = true;
        m_streamError = tr(
            "The answer is incomplete: it reached the server's token limit (finish_reason: length).\n"
            "Either the answer got too long or the chat no longer fits into the model's context. "
            "Thinking counts too.");
    }
    emit done(false, m_streamError, canResume);
}

// The server started to answer (HTTP 200) but the stream ended too early.
QString ChatClient::describeInterruption(QNetworkReply *r) const
{
    QString reason;
    if (r->error() == QNetworkReply::NoError)
        reason = tr("The server ended the response without marking it as finished.");
    else if (r->error() == QNetworkReply::OperationCanceledError)
        reason = tr("Timeout: no data received for %1 seconds.").arg(kTimeoutMs / 1000);
    else
        reason = tr("%1 (network error %2)").arg(r->errorString()).arg(int(r->error()));
    const bool http2 = r->attribute(QNetworkRequest::Http2WasUsedAttribute).toBool();
    return tr("The answer was cut off, the text so far may be incomplete.\n%1\n"
              "%2 s after sending, %3 s after the last data, %4\n%5")
        .arg(reason)
        .arg(m_sinceStart.elapsed() / 1000.0, 0, 'f', 1)
        .arg(m_sinceData.elapsed() / 1000.0, 0, 'f', 1)
        .arg(http2 ? QStringLiteral("HTTP/2") : QStringLiteral("HTTP/1.1"), r->url().toString());
}

// For a 404: common mistakes in the base URL. Empty if it looks fine.
static QString baseUrlHint(const QUrl &requestUrl)
{
    // The first match is what apiUrl() added, a second one was entered by the user.
    static const QStringList endpoints = {QStringLiteral("/chat/completions"), QStringLiteral("/completions"),
                                          QStringLiteral("/responses"), QStringLiteral("/models")};
    const auto chopEndpoint = [](QString &url) {
        for (const QString &e : endpoints)
            if (url.endsWith(e)) {
                url.chop(e.size());
                return true;
            }
        return false;
    };
    QString base = requestUrl.toString();
    chopEndpoint(base);
    const bool tooLong = chopEndpoint(base);
    static const QRegularExpression version(QStringLiteral("/v\\d"));
    const bool noVersion = !QUrl(base).path().contains(version); // not every API is at /v1
    if (noVersion)
        base += QStringLiteral("/v1");
    if (tooLong)
        return ChatClient::tr("The base URL in the settings should not contain the last part of the address, "
                              "llm-penpal adds it itself. Try this base URL:\n%1").arg(base);
    if (noVersion)
        return ChatClient::tr("The base URL in the settings usually ends in /v1. Try this base URL:\n%1").arg(base);
    return QString();
}

QString ChatClient::describeError(QNetworkReply *r, const QByteArray &body)
{
    const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    QString msg;
    if (status > 0) {
        msg = QStringLiteral("HTTP %1 %2")
                  .arg(status)
                  .arg(r->attribute(QNetworkRequest::HttpReasonPhraseAttribute).toString());
        if (status < 400) // the status is fine, so the connection itself failed
            msg += QStringLiteral("\n") + r->errorString();
    } else {
        msg = r->errorString();
    }
    msg += QStringLiteral("\n") + r->url().toString();
    const QString hint = status == 404 ? baseUrlHint(r->request().url()) : QString();
    if (!hint.isEmpty())
        msg += QStringLiteral("\n\n") + hint;
    QByteArray b = body.trimmed();
    const QJsonDocument doc = QJsonDocument::fromJson(b);
    if (!doc.isNull())
        b = doc.toJson(QJsonDocument::Indented).trimmed();
    if (!b.isEmpty())
        msg += QStringLiteral("\n\n") + QString::fromUtf8(b.left(8000));
    return msg;
}

QNetworkReply *ChatClient::requestModels(QNetworkAccessManager *nam, const Profile &p)
{
    QNetworkRequest req = makeRequest(p, QStringLiteral("/models"));
    req.setTransferTimeout(30000);
    return nam->get(req);
}

QStringList ChatClient::parseModelList(const QByteArray &body)
{
    QStringList ids;
    const QJsonDocument doc = QJsonDocument::fromJson(body);
    QJsonArray arr = doc.object().value(QStringLiteral("data")).toArray();
    if (arr.isEmpty())
        arr = doc.object().value(QStringLiteral("models")).toArray();
    for (const QJsonValue &v : arr) {
        const QString id = v.toObject().value(QStringLiteral("id")).toString();
        if (!id.isEmpty())
            ids.append(id);
    }
    ids.removeDuplicates();
    std::sort(ids.begin(), ids.end());
    return ids;
}

qint64 ChatClient::parseContextSize(const QByteArray &body, const QString &model)
{
    const QJsonArray arr = QJsonDocument::fromJson(body).object().value(QStringLiteral("data")).toArray();
    for (const QJsonValue &v : arr) {
        const QJsonObject o = v.toObject();
        // Without a model name the server uses its only model.
        if (o.value(QStringLiteral("id")).toString() != model && !(model.isEmpty() && arr.size() == 1))
            continue;
        // vLLM, OpenRouter, llama.cpp
        for (const QJsonValue &n : {o.value(QStringLiteral("max_model_len")), o.value(QStringLiteral("context_length")),
                                    o.value(QStringLiteral("meta")).toObject().value(QStringLiteral("n_ctx"))})
            if (n.toDouble() > 0)
                return qint64(n.toDouble());
    }
    return 0;
}
