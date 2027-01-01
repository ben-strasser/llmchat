// SPDX-License-Identifier: GPL-3.0-or-later
//
// Tests for the protocol, the chat files, the config file and the display of
// text from the server. The protocol tests start a small server on this computer
// that sends a prepared response, so they need neither internet nor an API key.
#include "chatclient.h"
#include "config.h"
#include "copymenu.h"
#include "messagewidget.h"
#include "session.h"

#include <QApplication>
#include <QBuffer>
#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QLabel>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

// ---------------------------------------------------------------- test server

// Answers one request with the given parts, with a short pause between them,
// and closes the connection.
class FakeServer : public QTcpServer {
public:
    explicit FakeServer(const QList<QByteArray> &parts) : m_parts(parts)
    {
        connect(this, &QTcpServer::newConnection, this, [this] {
            QTcpSocket *s = nextPendingConnection();
            connect(s, &QTcpSocket::readyRead, this, [this, s] { onData(s); });
        });
        listen(QHostAddress::LocalHost);
    }

    QString baseUrl() const { return QString("http://127.0.0.1:%1/v1").arg(serverPort()); }

    QByteArray head; // request line and headers of the request
    QByteArray body; // and its content

private:
    void onData(QTcpSocket *s)
    {
        m_received += s->readAll();
        const int end = int(m_received.indexOf("\r\n\r\n"));
        if (end < 0 || !head.isEmpty())
            return;
        int length = 0;
        for (const QByteArray &line : m_received.left(end).split('\n'))
            if (line.toLower().startsWith("content-length:"))
                length = line.mid(15).trimmed().toInt();
        if (m_received.size() < end + 4 + length)
            return; // the rest is still on its way
        head = m_received.left(end);
        body = m_received.mid(end + 4);
        sendNext(s);
    }

    void sendNext(QTcpSocket *s)
    {
        if (m_parts.isEmpty()) {
            s->disconnectFromHost();
            return;
        }
        s->write(m_parts.takeFirst());
        QTimer::singleShot(20, s, [this, s] { sendNext(s); });
    }

    QList<QByteArray> m_parts;
    QByteArray m_received;
};

static const QByteArray kStream = "HTTP/1.1 200 OK\r\nContent-Type: text/event-stream\r\nConnection: close\r\n\r\n";
static const QByteArray kDone = "data: [DONE]\n\n";

// One piece of a streamed answer, for example delta("content", "Hi").
static QByteArray delta(const QString &field, const QString &text)
{
    const QJsonObject choice{{"index", 0}, {"delta", QJsonObject{{field, text}}}};
    return "data: " + QJsonDocument(QJsonObject{{"choices", QJsonArray{choice}}}).toJson(QJsonDocument::Compact)
           + "\n\n";
}

static QByteArray finish(const QString &reason)
{
    const QJsonObject choice{{"index", 0}, {"delta", QJsonObject()}, {"finish_reason", reason}};
    return "data: " + QJsonDocument(QJsonObject{{"choices", QJsonArray{choice}}}).toJson(QJsonDocument::Compact)
           + "\n\n";
}

// A response that is not streamed.
static QByteArray plain(const QByteArray &status, const QByteArray &body)
{
    return "HTTP/1.1 " + status + "\r\nContent-Type: application/json\r\nContent-Length: "
           + QByteArray::number(body.size()) + "\r\nConnection: close\r\n\r\n" + body;
}

static Message message(const QString &role, const QString &content, const QString &reasoning = QString())
{
    Message m;
    m.role = role;
    m.content = content;
    m.reasoning = reasoning;
    return m;
}

// Everything ChatClient reported about one request.
struct Result {
    QString content;
    QString reasoning;
    QJsonObject totalUsage;
    QJsonObject lastUsage;
    int doneCount = 0;
    bool stopped = false;
    QString error;
    bool canResume = false;

    QByteArray requestHead;
    QJsonObject request;
};

// Sends the chat to a server that responds with the given parts.
static Result ask(const QList<QByteArray> &response, Profile profile = Profile(),
                  const QList<Message> &chat = {message("user", "Hello")}, bool stopAtFirstText = false)
{
    FakeServer server(response);
    if (profile.baseUrl.isEmpty())
        profile.baseUrl = server.baseUrl();
    else // only the path is given
        profile.baseUrl = server.baseUrl().remove("/v1") + profile.baseUrl;

    Result r;
    ChatClient client;
    QObject::connect(&client, &ChatClient::contentDelta, &client, [&](const QString &t) {
        r.content += t;
        if (stopAtFirstText)
            client.stop();
    });
    QObject::connect(&client, &ChatClient::reasoningDelta, &client, [&](const QString &t) { r.reasoning += t; });
    QObject::connect(&client, &ChatClient::usageReceived, &client,
                     [&](const QJsonObject &total, const QJsonObject &last) {
                         r.totalUsage = total;
                         r.lastUsage = last;
                     });
    QObject::connect(&client, &ChatClient::done, &client, [&](bool stopped, const QString &error, bool canResume) {
        ++r.doneCount;
        r.stopped = stopped;
        r.error = error;
        r.canResume = canResume;
    });
    QString error;
    if (!client.start(profile, chat, &error)) {
        r.error = error;
        return r;
    }
    (void)QTest::qWaitFor([&] { return r.doneCount > 0; }, 5000);
    QTest::qWait(30); // done() must not be emitted a second time
    r.requestHead = server.head;
    r.request = QJsonDocument::fromJson(server.body).object();
    return r;
}

// --------------------------------------------------------------------- tests

class Tests : public QObject {
    Q_OBJECT

private slots:
    void initTestCase();

    // what the server sends
    void streamedAnswer();
    void answerInSmallPieces();
    void thinking_data();
    void thinking();
    void serverThatDoesNotStream();
    void tokenLimit();
    void connectionLost();
    void endWithoutMark();
    void connectionLostAfterTheEnd();
    void errorWhileStreaming();
    void httpError();
    void wrongBaseUrl();
    void stop();
    void usage();

    // what llm-penpal sends
    void emptyFieldsAreNotSent();
    void allFieldsAreSent();
    void earlierThinking();
    void continueAnswer();
    void continueThinking();
    void continueRefused();
    void invalidBaseUrl_data();
    void invalidBaseUrl();

    // the model list
    void modelList();
    void contextSize();

    // files
    void chatFile();
    void damagedChatFile();
    void deleteChat();
    void copyOfChat();
    void titleOfChat();
    void configFile();
    void apiKeyFromEnvironment();

    // text from the server on the screen
    void imagesAreNotLoaded_data();
    void imagesAreNotLoaded();
    void imageSyntaxInCode();
    void errorsAreShownRaw();

private:
    QTemporaryDir m_dir;
};

void Tests::initTestCase()
{
    // The tests must never touch the real config file.
    QVERIFY(m_dir.isValid());
    qputenv("XDG_CONFIG_HOME", m_dir.path().toLocal8Bit());
    qputenv("XDG_DATA_HOME", m_dir.path().toLocal8Bit());
    QVERIFY(AppConfig::configFilePath().startsWith(m_dir.path()));
}

// ------------------------------------------------------ what the server sends

void Tests::streamedAnswer()
{
    const Result r = ask({kStream, delta("content", "Hi"), delta("content", " there"), finish("stop"), kDone});
    QCOMPARE(r.content, "Hi there");
    QCOMPARE(r.error, "");
    QCOMPARE(r.doneCount, 1);
    QVERIFY(!r.stopped);
    QVERIFY(!r.canResume);
}

// The network can cut the data anywhere, even in the middle of a character.
void Tests::answerInSmallPieces()
{
    // toJson() does not escape the ü, it consists of two bytes
    const QByteArray data = ": a comment\r\n\r\n" + delta("content", "für") + delta("content", " dich") + kDone;
    const int umlaut = int(data.indexOf("\xC3\xBC"));
    QVERIFY(umlaut > 0);
    const Result r = ask({kStream, data.left(5), data.mid(5, umlaut + 1 - 5), data.mid(umlaut + 1, 30),
                          data.mid(umlaut + 31)});
    QCOMPARE(r.content, "für dich");
    QCOMPARE(r.error, "");
}

void Tests::thinking_data()
{
    QTest::addColumn<QString>("field");
    QTest::newRow("reasoning_content") << "reasoning_content";
    QTest::newRow("reasoning") << "reasoning";
}

void Tests::thinking()
{
    QFETCH(QString, field);
    const Result r = ask({kStream, delta(field, "Hmm"), delta(field, "..."), delta("content", "Yes"), kDone});
    QCOMPARE(r.reasoning, "Hmm...");
    QCOMPARE(r.content, "Yes");
}

void Tests::serverThatDoesNotStream()
{
    const Result r = ask({plain("200 OK", R"({"choices":[{"message":{"content":"Hi","reasoning":"Hmm"},
                                              "finish_reason":"stop"}]})")});
    QCOMPARE(r.content, "Hi");
    QCOMPARE(r.reasoning, "Hmm");
    QCOMPARE(r.error, "");
}

void Tests::tokenLimit()
{
    const Result r = ask({kStream, delta("content", "Hi"), finish("length"), kDone});
    QCOMPARE(r.content, "Hi");
    QVERIFY(r.error.contains("token limit"));
    QVERIFY(r.canResume);
}

void Tests::connectionLost()
{
    // announces more data than it sends
    QByteArray head = kStream;
    head.replace("Connection: close", "Content-Length: 100000");
    const Result r = ask({head, delta("content", "Hi")});
    QCOMPARE(r.content, "Hi");
    QVERIFY(r.error.contains("cut off"));
    QVERIFY(r.canResume);
}

// The connection was closed properly, but the answer may still be incomplete.
void Tests::endWithoutMark()
{
    const Result r = ask({kStream, delta("content", "Hi")});
    QCOMPARE(r.content, "Hi");
    QVERIFY(r.error.contains("without marking it as finished"));
    QVERIFY(!r.canResume); // such a server would be asked forever
}

void Tests::connectionLostAfterTheEnd()
{
    QByteArray head = kStream;
    head.replace("Connection: close", "Content-Length: 100000");
    const Result r = ask({head, delta("content", "Hi"), finish("stop")});
    QCOMPARE(r.content, "Hi");
    QCOMPARE(r.error, "");
}

void Tests::errorWhileStreaming()
{
    const Result r = ask({kStream, delta("content", "Hi"), "data: {\"error\":{\"message\":\"out of memory\"}}\n\n"});
    QCOMPARE(r.content, "Hi");
    QVERIFY(r.error.contains("out of memory"));
}

void Tests::httpError()
{
    const Result r = ask({plain("401 Unauthorized", R"({"error":{"message":"bad key"}})")});
    QVERIFY(r.error.contains("401"));
    QVERIFY(r.error.contains("bad key")); // the text of the server is always shown
    QCOMPARE(r.content, "");
    QCOMPARE(r.doneCount, 1);
    QVERIFY(!r.canResume);
}

void Tests::wrongBaseUrl()
{
    const QByteArray notFound = plain("404 Not Found", "{}");
    Profile p;
    p.baseUrl = "/api"; // /v1 is missing
    QVERIFY(ask({notFound}, p).error.contains("/api/v1"));
    p.baseUrl = "/v1/chat/completions"; // llm-penpal adds this part itself
    QVERIFY(ask({notFound}, p).error.contains("should not contain the last part"));
    p.baseUrl = "/v1"; // looks fine, so there is no hint
    QVERIFY(!ask({notFound}, p).error.contains("base URL"));
}

void Tests::stop()
{
    const Result r = ask({kStream, delta("content", "Hi"), delta("content", " there"), kDone}, Profile(),
                         {message("user", "Hello")}, true);
    QCOMPARE(r.content, "Hi");
    QVERIFY(r.stopped);
    QCOMPARE(r.error, "");
    QCOMPARE(r.doneCount, 1);
}

// A continued answer consists of several requests, and all of them are billed.
void Tests::usage()
{
    Message unfinished = message("assistant", "Hi");
    unfinished.usage = QJsonObject{{"prompt_tokens", 10}, {"completion_tokens", 5}};
    const Result r = ask({kStream, delta("content", " there"),
                          "data: {\"choices\":[],\"usage\":{\"prompt_tokens\":15,\"completion_tokens\":2}}\n\n", kDone},
                         Profile(), {message("user", "Hello"), unfinished});
    QCOMPARE(r.lastUsage.value("prompt_tokens").toInt(), 15);
    QCOMPARE(r.totalUsage.value("prompt_tokens").toInt(), 25);
    QCOMPARE(r.totalUsage.value("completion_tokens").toInt(), 7);
}

// -------------------------------------------------------- what llm-penpal sends

static QJsonObject chatMessage(const QString &role, const QString &content)
{
    return {{"role", role}, {"content", content}};
}

void Tests::emptyFieldsAreNotSent()
{
    Profile p;
    p.streamUsage = false;
    const Result r = ask({kStream, kDone}, p);
    const QJsonObject expected{{"stream", true}, {"messages", QJsonArray{chatMessage("user", "Hello")}}};
    QCOMPARE(r.request, expected);
    QVERIFY(r.requestHead.startsWith("POST /v1/chat/completions "));
    QVERIFY(!r.requestHead.toLower().contains("authorization"));
}

void Tests::allFieldsAreSent()
{
    Profile p;
    p.apiKey = "secret";
    p.model = "some-model";
    p.reasoningEffort = "high";
    p.systemPrompt = "Be brief.";
    const Result r = ask({kStream, kDone}, p);
    const QJsonObject expected{
        {"model", "some-model"},
        {"stream", true},
        {"stream_options", QJsonObject{{"include_usage", true}}},
        {"reasoning_effort", "high"},
        {"messages", QJsonArray{chatMessage("system", "Be brief."), chatMessage("user", "Hello")}}};
    QCOMPARE(r.request, expected);
    QVERIFY(r.requestHead.contains("Authorization: Bearer secret"));
}

void Tests::earlierThinking()
{
    const QList<Message> chat{message("user", "Hello"), message("assistant", "Hi", "Hmm"), message("user", "Bye")};
    Profile p;
    QJsonObject answer = chatMessage("assistant", "Hi");
    QCOMPARE(ask({kStream, kDone}, p, chat).request.value("messages").toArray(),
             (QJsonArray{chatMessage("user", "Hello"), answer, chatMessage("user", "Bye")}));
    p.sendThinking = true;
    answer["reasoning"] = "Hmm";
    QCOMPARE(ask({kStream, kDone}, p, chat).request.value("messages").toArray(),
             (QJsonArray{chatMessage("user", "Hello"), answer, chatMessage("user", "Bye")}));
}

void Tests::continueAnswer()
{
    const Result r = ask({kStream, delta("content", " there"), kDone}, Profile(),
                         {message("user", "Hello"), message("assistant", "Hi", "Hmm")});
    QCOMPARE(r.content, " there");
    QCOMPARE(r.request.value("continue_final_message"), QJsonValue(true));
    QCOMPARE(r.request.value("add_generation_prompt"), QJsonValue(false));
    QCOMPARE(r.request.value("messages").toArray(),
             (QJsonArray{chatMessage("user", "Hello"), chatMessage("assistant", "<think>Hmm</think>Hi")}));
}

// Broken off while thinking: the model has to go on thinking.
void Tests::continueThinking()
{
    const Result r = ask({kStream, kDone}, Profile(), {message("user", "Hello"), message("assistant", "", "Hmm")});
    QCOMPARE(r.request.value("messages").toArray().last().toObject(), chatMessage("assistant", "<think>Hmm"));
}

void Tests::continueRefused()
{
    const Result r = ask({plain("400 Bad Request", R"({"error":"unknown field"})")}, Profile(),
                         {message("user", "Hello"), message("assistant", "Hi")});
    QVERIFY(r.error.contains("refused to continue"));
    QVERIFY(r.error.contains("unknown field"));
    QVERIFY(!r.canResume);
}

void Tests::invalidBaseUrl_data()
{
    QTest::addColumn<QString>("url");
    QTest::addColumn<QString>("suggestion"); // empty = the URL is fine
    QTest::newRow("https") << "https://example.com/v1" << "";
    QTest::newRow("http") << "http://localhost:8080/v1" << "";
    QTest::newRow("empty") << "" << "no base URL";
    QTest::newRow("no scheme") << "example.com/v1" << "https://example.com/v1";
    QTest::newRow("no scheme, local") << "localhost:8080/v1" << "http://localhost:8080/v1";
    QTest::newRow("typing mistake") << "htps://example.com/v1" << "https://example.com/v1";
}

void Tests::invalidBaseUrl()
{
    QFETCH(QString, url);
    QFETCH(QString, suggestion);
    Profile p;
    p.baseUrl = url;
    const QString error = ChatClient::checkBaseUrl(p);
    if (suggestion.isEmpty())
        QCOMPARE(error, "");
    else
        QVERIFY2(error.contains(suggestion), qPrintable(error));
}

// ------------------------------------------------------------ the model list

void Tests::modelList()
{
    QCOMPARE(ChatClient::parseModelList(R"({"data":[{"id":"b"},{"id":"a"},{"id":"b"},{}]})"), (QStringList{"a", "b"}));
    QCOMPARE(ChatClient::parseModelList("not JSON"), QStringList());
}

void Tests::contextSize()
{
    const QByteArray list = R"({"data":[{"id":"vllm","max_model_len":1000},{"id":"openrouter","context_length":2000},
                                        {"id":"llama.cpp","meta":{"n_ctx":3000}},{"id":"unknown"}]})";
    QCOMPARE(ChatClient::parseContextSize(list, "vllm"), 1000);
    QCOMPARE(ChatClient::parseContextSize(list, "openrouter"), 2000);
    QCOMPARE(ChatClient::parseContextSize(list, "llama.cpp"), 3000);
    QCOMPARE(ChatClient::parseContextSize(list, "unknown"), 0);
    QCOMPARE(ChatClient::parseContextSize(list, ""), 0); // could be any of them
}

// --------------------------------------------------------------------- files

void Tests::chatFile()
{
    const SessionStore store(m_dir.filePath("chats"));
    const SessionPtr s = Session::create();
    s->title = "Grüße";
    s->profile = "my profile";
    Message answer = message("assistant", "```cpp\nint x = 0;\n```", "Hmm\n");
    answer.model = "some-model";
    answer.usage = QJsonObject{{"prompt_tokens", 10}};
    answer.contextTokens = 15;
    s->messages = {message("user", "  <b>\"Hello\"</b>\t🙂\n"), answer};
    QString error;
    QVERIFY2(store.save(*s, &error), qPrintable(error));

    QStringList errors;
    const auto loaded = store.loadAll(&errors);
    QCOMPARE(errors, QStringList());
    QCOMPARE(int(loaded.size()), 1);
    const Session &l = *loaded[0];
    QCOMPARE(l.id, s->id);
    QCOMPARE(l.title, s->title);
    QCOMPARE(l.profile, s->profile);
    QCOMPARE(l.created, s->created);
    QCOMPARE(l.updated, s->updated);
    QCOMPARE(l.messages.size(), 2);
    for (int i = 0; i < 2; ++i) {
        QCOMPARE(l.messages[i].role, s->messages[i].role);
        QCOMPARE(l.messages[i].content, s->messages[i].content);
        QCOMPARE(l.messages[i].reasoning, s->messages[i].reasoning);
        QCOMPARE(l.messages[i].model, s->messages[i].model);
        QCOMPARE(l.messages[i].usage, s->messages[i].usage);
        QCOMPARE(l.messages[i].contextTokens, s->messages[i].contextTokens);
    }
    // Chats are private.
    QVERIFY(!(QFile::permissions(s->filePath) & (QFile::ReadGroup | QFile::ReadOther)));
}

void Tests::damagedChatFile()
{
    const SessionStore store(m_dir.filePath("damaged"));
    const SessionPtr s = Session::create();
    QVERIFY(store.save(*s, nullptr));
    QFile bad(m_dir.filePath("damaged/0-bad.json")); // loaded first
    QVERIFY(bad.open(QIODevice::WriteOnly));
    bad.write("{\"title\": \"Hel");
    bad.close();

    QStringList errors;
    const auto loaded = store.loadAll(&errors);
    QCOMPARE(int(loaded.size()), 1);
    QCOMPARE(loaded[0]->id, s->id);
    QCOMPARE(errors.size(), 1);
    QVERIFY(errors[0].contains("0-bad.json"));
}

void Tests::deleteChat()
{
    const SessionStore store(m_dir.filePath("deleted"));
    const SessionPtr s = Session::create();
    QVERIFY(store.remove(*s)); // never saved
    QVERIFY(store.save(*s, nullptr));
    QVERIFY(QFile::exists(s->filePath));
    QVERIFY(store.remove(*s));
    QVERIFY(!QFile::exists(s->filePath));
}

void Tests::copyOfChat()
{
    const SessionPtr s = Session::create();
    s->title = "Hello";
    s->filePath = "/some/file.json";
    s->messages = {message("user", "Hello"), message("assistant", "")}; // still waiting for the answer
    const SessionPtr copy = Session::copyOf(*s);
    QCOMPARE(copy->title, "Hello (copy)");
    QCOMPARE(copy->messages.size(), 1);
    QVERIFY(copy->id != s->id);
    QCOMPARE(copy->filePath, ""); // otherwise it would overwrite the original
}

void Tests::titleOfChat()
{
    QCOMPARE(Session::titleFor("  Hello\nthere "), "Hello there");
    QCOMPARE(Session::titleFor("one two three four five six"), "one two three four five six");
    QCOMPARE(Session::titleFor("one two three four five six seven"), "one two three four five six…");
    QCOMPARE(Session::titleFor(QString(100, 'x')), QString(60, 'x') + "…");
    QCOMPARE(Session::titleFor(" \n"), Session::defaultTitle());
}

void Tests::configFile()
{
    QVERIFY(AppConfig::load().profiles.isEmpty()); // first start

    AppConfig c;
    for (int i = 1; i <= 11; ++i) { // more than 9, because "profile10" sorts before "profile2"
        Profile p;
        p.name = QString("Profile no. %1").arg(i);
        c.profiles.append(p);
    }
    Profile &p = c.profiles[1];
    p.baseUrl = "https://example.com/v1";
    p.apiKey = "a,b;c=\"d\"%20";
    p.model = "some/model";
    p.reasoningEffort = "high";
    p.systemPrompt = "Be brief, please.\nAnswer in \"German\": Grüße; 100%";
    p.streamUsage = false;
    p.autoContinue = true;
    p.sendThinking = true;
    c.activeProfile = p.name;
    c.sessionsDir = "/some/folder, with a comma";
    c.showMarkdown = false;
    c.confirmDelete = false;
    c.save();

    AppConfig l = AppConfig::load();
    QCOMPARE(l.profiles.size(), 11);
    for (int i = 0; i < 11; ++i)
        QCOMPARE(l.profiles[i].name, c.profiles[i].name);
    QCOMPARE(l.profiles[1].baseUrl, p.baseUrl);
    QCOMPARE(l.profiles[1].apiKey, p.apiKey);
    QCOMPARE(l.profiles[1].model, p.model);
    QCOMPARE(l.profiles[1].reasoningEffort, p.reasoningEffort);
    QCOMPARE(l.profiles[1].systemPrompt, p.systemPrompt);
    QCOMPARE(l.profiles[1].streamUsage, false);
    QCOMPARE(l.profiles[1].autoContinue, true);
    QCOMPARE(l.profiles[1].sendThinking, true);
    QCOMPARE(l.activeIndex(), 1);
    QCOMPARE(l.sessionsDir, c.sessionsDir);
    QCOMPARE(l.showMarkdown, false);
    QCOMPARE(l.confirmDelete, false);
    // The file contains API keys.
    QVERIFY(!(QFile::permissions(AppConfig::configFilePath()) & (QFile::ReadGroup | QFile::ReadOther)));

    // Removed profiles must not come back.
    l.profiles.resize(1);
    l.save();
    QCOMPARE(AppConfig::load().profiles.size(), 1);
}

void Tests::apiKeyFromEnvironment()
{
    qputenv("LLM_PENPAL_TEST_KEY", "secret");
    Profile p;
    p.apiKey = "env:LLM_PENPAL_TEST_KEY";
    QCOMPARE(p.resolvedApiKey(), "secret");
    p.apiKey = " secret2 ";
    QCOMPARE(p.resolvedApiKey(), "secret2");
}

// -------------------------------------------- text from the server on the screen

void Tests::imagesAreNotLoaded_data()
{
    QTest::addColumn<QString>("link");
    QImage red(50, 50, QImage::Format_RGB32);
    red.fill(Qt::red);
    const QString file = m_dir.filePath("red.bmp");
    QVERIFY(red.save(file));
    QByteArray bmp;
    QBuffer buffer(&bmp);
    QVERIFY(red.save(&buffer, "BMP"));

    QTest::newRow("file URL") << "![x](" + QUrl::fromLocalFile(file).toString() + ")";
    QTest::newRow("path") << "![x](" + file + ")";
    QTest::newRow("no description") << "![](" + file + ")";
    QTest::newRow("reference") << "![x][1]\n\n[1]: " + file;
    QTest::newRow("in a link") << "[![x](" + file + ")](https://example.com)";
    QTest::newRow("in a table") << "| a |\n|---|\n| ![x](" + file + ") |";
    QTest::newRow("in the text") << "![x](data:image/bmp;base64," + QString::fromLatin1(bmp.toBase64()) + ")";
}

void Tests::imagesAreNotLoaded()
{
    QFETCH(QString, link);
    Message m;
    m.role = "assistant";
    m.content = "Look: " + link;
    MessageWidget w(0, m, true, 600);
    const QImage shown = w.grab().toImage();
    QVERIFY(shown.width() > 100);
    for (int y = 0; y < shown.height(); ++y)
        for (int x = 0; x < shown.width(); ++x)
            QVERIFY2(shown.pixelColor(x, y) != QColor(Qt::red), "the image was loaded");
}

void Tests::imageSyntaxInCode()
{
    Message m;
    m.role = "assistant";
    m.content = "```\n![x](file:///a.png)\n```\n";
    MessageWidget w(0, m, true, 600);
    bool found = false;
    for (const QTextBrowser *b : w.findChildren<QTextBrowser *>())
        found = found || b->toPlainText().contains("![x](file:///a.png)");
    QVERIFY(found);
}

void Tests::errorsAreShownRaw()
{
    QLabel label;
    makeCopyable(&label);
    QCOMPARE(label.textFormat(), Qt::PlainText);
}

int main(int argc, char **argv)
{
    qputenv("QT_QPA_PLATFORM", "offscreen"); // no windows
    QApplication app(argc, argv);
    Tests tests;
    return QTest::qExec(&tests, argc, argv);
}
#include "tests.moc"
