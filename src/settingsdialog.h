// SPDX-License-Identifier: GPL-3.0-or-later
#ifndef LLM_PENPAL_SETTINGSDIALOG_H
#define LLM_PENPAL_SETTINGSDIALOG_H

#include "config.h"

#include <QDialog>
#include <QNetworkAccessManager>
#include <QPointer>

class QCheckBox;
class QComboBox;
class QLabel;
class QLineEdit;
class QListWidget;
class QNetworkReply;
class QPlainTextEdit;
class QPushButton;

class SettingsDialog : public QDialog {
    Q_OBJECT
public:
    explicit SettingsDialog(const AppConfig &config, QWidget *parent = nullptr);
    AppConfig config() const { return m_config; }

    void accept() override;

private:
    void loadProfile(int row);
    void storeProfile(int row);
    Profile profileFromFields() const;
    void addProfile(bool duplicate);
    void removeProfile();
    void fetchModels();
    void setTestResult(const QString &text, bool ok);

    AppConfig m_config;
    int m_row = -1;

    QListWidget *m_list;
    QPushButton *m_removeBtn;
    QWidget *m_form;
    QLineEdit *m_name;
    QLineEdit *m_baseUrl;
    QLineEdit *m_apiKey;
    QComboBox *m_model;
    QLineEdit *m_effort;
    QPlainTextEdit *m_systemPrompt;
    QCheckBox *m_streamUsage;
    QCheckBox *m_autoContinue;
    QCheckBox *m_sendThinking;
    QLabel *m_testResult;
    QLineEdit *m_sessionsDir;
    QCheckBox *m_confirmDelete;

    QNetworkAccessManager m_nam;
    QPointer<QNetworkReply> m_modelsReply;
};

#endif // LLM_PENPAL_SETTINGSDIALOG_H
