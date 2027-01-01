// SPDX-License-Identifier: GPL-3.0-or-later
#include "config.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSettings>
#include <QStandardPaths>
#include <QStringList>

#include <algorithm>

QString Profile::resolvedApiKey() const
{
    const QString k = apiKey.trimmed();
    if (k.startsWith(QLatin1String("env:")))
        return qEnvironmentVariable(k.mid(4).trimmed().toLocal8Bit().constData());
    return k;
}

QString AppConfig::configFilePath()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppConfigLocation)
           + QStringLiteral("/llm-penpal.ini");
}

QString AppConfig::defaultSessionsDir()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation)
           + QStringLiteral("/sessions");
}

// Hand-written ini values containing commas are parsed by QSettings as string
// lists; join them back so e.g. a system prompt survives.
static QString readString(const QSettings &s, const QString &key, const QString &def = {})
{
    const QVariant v = s.value(key, def);
    if (v.typeId() == QMetaType::QStringList)
        return v.toStringList().join(QStringLiteral(", "));
    return v.toString();
}

// The sections [profile1], [profile2], … in this order.
static QStringList profileGroups(const QSettings &s)
{
    static const QRegularExpression re(QStringLiteral("^profile\\d+$"));
    QStringList groups = s.childGroups().filter(re);
    std::sort(groups.begin(), groups.end(), [](const QString &a, const QString &b) {
        return a.size() != b.size() ? a.size() < b.size() : a < b; // 2 before 10
    });
    return groups;
}

static Profile readProfile(const QSettings &s, int number)
{
    Profile p;
    p.name = readString(s, QStringLiteral("name"));
    p.baseUrl = readString(s, QStringLiteral("base_url"));
    p.apiKey = readString(s, QStringLiteral("api_key"));
    p.model = readString(s, QStringLiteral("model"));
    p.reasoningEffort = readString(s, QStringLiteral("reasoning_effort"));
    p.systemPrompt = readString(s, QStringLiteral("system_prompt"));
    p.streamUsage = s.value(QStringLiteral("stream_usage"), true).toBool();
    p.autoContinue = s.value(QStringLiteral("auto_continue"), false).toBool();
    p.sendThinking = s.value(QStringLiteral("send_thinking"), false).toBool();
    if (p.name.isEmpty())
        p.name = QStringLiteral("Profile %1").arg(number);
    return p;
}

AppConfig AppConfig::load()
{
    AppConfig c;
    QSettings s(configFilePath(), QSettings::IniFormat);

    for (const QString &group : profileGroups(s)) {
        s.beginGroup(group);
        c.profiles.append(readProfile(s, int(c.profiles.size()) + 1));
        s.endGroup();
    }
    c.activeProfile = readString(s, QStringLiteral("active_profile"));
    c.sessionsDir = readString(s, QStringLiteral("sessions_dir"), defaultSessionsDir());
    c.showMarkdown = s.value(QStringLiteral("show_markdown"), true).toBool();
    c.confirmDelete = s.value(QStringLiteral("confirm_delete"), true).toBool();
    return c;
}

void AppConfig::save() const
{
    QDir().mkpath(QFileInfo(configFilePath()).absolutePath());
    QSettings s(configFilePath(), QSettings::IniFormat);
    for (const QString &group : profileGroups(s))
        s.remove(group);
    for (int i = 0; i < profiles.size(); ++i) {
        const Profile &p = profiles[i];
        s.beginGroup(QStringLiteral("profile%1").arg(i + 1));
        s.setValue(QStringLiteral("name"), p.name);
        s.setValue(QStringLiteral("base_url"), p.baseUrl);
        s.setValue(QStringLiteral("api_key"), p.apiKey);
        s.setValue(QStringLiteral("model"), p.model);
        s.setValue(QStringLiteral("reasoning_effort"), p.reasoningEffort);
        s.setValue(QStringLiteral("system_prompt"), p.systemPrompt);
        s.setValue(QStringLiteral("stream_usage"), p.streamUsage);
        s.setValue(QStringLiteral("auto_continue"), p.autoContinue);
        s.setValue(QStringLiteral("send_thinking"), p.sendThinking);
        s.endGroup();
    }
    s.setValue(QStringLiteral("active_profile"), activeProfile);
    s.setValue(QStringLiteral("sessions_dir"), sessionsDir);
    s.setValue(QStringLiteral("show_markdown"), showMarkdown);
    s.setValue(QStringLiteral("confirm_delete"), confirmDelete);
    s.sync();
    // The file can contain API keys, so other users must not be able to read it.
    QFile::setPermissions(configFilePath(), QFile::ReadOwner | QFile::WriteOwner);
}

int AppConfig::activeIndex() const
{
    for (int i = 0; i < profiles.size(); ++i)
        if (profiles[i].name == activeProfile)
            return i;
    return profiles.isEmpty() ? -1 : 0;
}
