// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_CONFIG_H
#define LLM_PENPAL_CONFIG_H

#include <QList>
#include <QString>

// One complete backend configuration. There are deliberately no sub-configs:
// "GLM, thinking low" and "GLM, thinking high" are two separate profiles.
struct Profile {
    QString name;
    QString baseUrl;         // e.g. http://localhost:8080/v1
    QString apiKey;          // literal key, or "env:VARNAME" to read from environment
    QString model;           // empty = field not sent
    QString reasoningEffort; // empty = field not sent
    QString systemPrompt;    // empty = no system message
    bool streamUsage = true; // send stream_options.include_usage
    bool autoContinue = false; // keep continuing incomplete answers
    bool sendThinking = false; // send the thinking of earlier answers with the chat

    QString resolvedApiKey() const;
};

struct AppConfig {
    QList<Profile> profiles;
    QString activeProfile;
    QString sessionsDir = defaultSessionsDir();
    bool showMarkdown = true; // false: show answers as plain text
    bool confirmDelete = true; // ask before deleting a chat

    static QString configFilePath();
    static QString defaultSessionsDir();
    static AppConfig load();
    void save() const;

    int activeIndex() const;
};

#endif // LLM_PENPAL_CONFIG_H
