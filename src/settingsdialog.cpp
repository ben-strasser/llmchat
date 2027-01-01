// SPDX-License-Identifier: GPL-3.0-or-later
#include "settingsdialog.h"
#include "chatclient.h"
#include "copymenu.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QMessageBox>
#include <QNetworkReply>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QSet>
#include <QSplitter>
#include <QVBoxLayout>

// As HTML, because Qt only wraps the lines of long tooltips in HTML.
static void setTip(QWidget *w, const QString &text)
{
    w->setToolTip(QStringLiteral("<p>") + text.toHtmlEscaped().replace(QLatin1String("\n"), QLatin1String("</p><p>"))
                  + QStringLiteral("</p>"));
}

SettingsDialog::SettingsDialog(const AppConfig &config, QWidget *parent)
    : QDialog(parent), m_config(config)
{
    setWindowTitle(tr("Settings"));
    resize(860, 600);

    // --- profile list ---
    m_list = new QListWidget(this);
    auto *addBtn = new QPushButton(tr("Add"), this);
    auto *dupBtn = new QPushButton(tr("Duplicate"), this);
    m_removeBtn = new QPushButton(tr("Remove"), this);
    auto *listBox = new QWidget(this);
    auto *ll = new QVBoxLayout(listBox);
    ll->setContentsMargins(0, 0, 0, 0);
    ll->addWidget(new QLabel(tr("Profiles"), listBox));
    ll->addWidget(m_list, 1);
    auto *lb = new QHBoxLayout;
    lb->addWidget(addBtn);
    lb->addWidget(dupBtn);
    lb->addWidget(m_removeBtn);
    ll->addLayout(lb);

    // --- profile form ---
    m_form = new QWidget(this);
    auto *fl = new QFormLayout(m_form);
    m_name = new QLineEdit(m_form);
    m_baseUrl = new QLineEdit(m_form);
    m_baseUrl->setPlaceholderText(QStringLiteral("https://example.com/v1"));
    m_apiKey = new QLineEdit(m_form);
    m_apiKey->setEchoMode(QLineEdit::Password);
    m_apiKey->setPlaceholderText(tr("empty = no Authorization header; env:NAME reads a variable"));
    auto *showKey = new QCheckBox(tr("Show"), m_form);
    auto *keyRow = new QHBoxLayout;
    keyRow->addWidget(m_apiKey, 1);
    keyRow->addWidget(showKey);
    connect(showKey, &QCheckBox::toggled, this, [this](bool on) {
        m_apiKey->setEchoMode(on ? QLineEdit::Normal : QLineEdit::Password);
    });

    m_model = new QComboBox(m_form);
    m_model->setEditable(true);
    m_model->setInsertPolicy(QComboBox::NoInsert);
    m_model->lineEdit()->setPlaceholderText(tr("empty = not sent"));
    auto *fetchBtn = new QPushButton(tr("Test / fetch models"), m_form);
    auto *modelRow = new QHBoxLayout;
    modelRow->addWidget(m_model, 1);
    modelRow->addWidget(fetchBtn);
    connect(fetchBtn, &QPushButton::clicked, this, &SettingsDialog::fetchModels);

    m_effort = new QLineEdit(m_form);
    m_effort->setPlaceholderText(tr("empty = not sent, the server decides"));

    m_systemPrompt = new QPlainTextEdit(m_form);
    m_systemPrompt->setPlaceholderText(tr("Optional system prompt"));
    m_systemPrompt->setMaximumHeight(90);
    m_streamUsage = new QCheckBox(tr("Show how many tokens are used"), m_form);
    m_autoContinue = new QCheckBox(tr("Keep continuing incomplete answers"), m_form);
    m_sendThinking = new QCheckBox(tr("Send earlier thinking back"), m_form);
    m_testResult = new QLabel(m_form);
    m_testResult->setWordWrap(true);
    makeCopyable(m_testResult);

    fl->addRow(tr("Name:"), m_name);
    fl->addRow(tr("Base URL:"), m_baseUrl);
    fl->addRow(tr("API key:"), keyRow);
    fl->addRow(tr("Model:"), modelRow);
    fl->addRow(tr("Reasoning effort:"), m_effort);
    fl->addRow(tr("System prompt:"), m_systemPrompt);
    fl->addRow(QString(), m_streamUsage);
    fl->addRow(QString(), m_autoContinue);
    fl->addRow(QString(), m_sendThinking);
    fl->addRow(QString(), m_testResult);

    auto *split = new QSplitter(this);
    split->addWidget(listBox);
    split->addWidget(m_form);
    split->setStretchFactor(1, 1);
    split->setSizes({220, 640});

    // --- general ---
    auto *general = new QGroupBox(tr("General"), this);
    auto *gl = new QFormLayout(general);
    m_sessionsDir = new QLineEdit(m_config.sessionsDir, general);
    auto *browse = new QPushButton(tr("Browse…"), general);
    auto *dirRow = new QHBoxLayout;
    dirRow->addWidget(m_sessionsDir, 1);
    dirRow->addWidget(browse);
    auto *reset = new QPushButton(tr("Reset to default"), general);
    dirRow->addWidget(reset);
    connect(reset, &QPushButton::clicked, this, [this] { m_sessionsDir->setText(AppConfig::defaultSessionsDir()); });
    const auto updateReset = [reset](const QString &dir) { reset->setEnabled(dir != AppConfig::defaultSessionsDir()); };
    connect(m_sessionsDir, &QLineEdit::textChanged, reset, updateReset);
    updateReset(m_sessionsDir->text());
    connect(browse, &QPushButton::clicked, this, [this] {
        const QString d = QFileDialog::getExistingDirectory(this, tr("Sessions directory"),
                                                            m_sessionsDir->text());
        if (!d.isEmpty())
            m_sessionsDir->setText(d);
    });
    gl->addRow(tr("Sessions directory:"), dirRow);
    auto *cfgPath = new QLabel(AppConfig::configFilePath(), general);
    makeCopyable(cfgPath);
    gl->addRow(tr("Config file:"), cfgPath);
    m_confirmDelete = new QCheckBox(tr("Ask before deleting a chat"), general);
    m_confirmDelete->setChecked(m_config.confirmDelete);
    gl->addRow(QString(), m_confirmDelete);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(buttons, &QDialogButtonBox::accepted, this, &SettingsDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, this, &SettingsDialog::reject);

    auto *main = new QVBoxLayout(this);
    main->addWidget(split, 1);
    main->addWidget(general);
    main->addWidget(buttons);

    // --- tooltips, for a field also on its label ---
    const auto tip = [](QFormLayout *form, QWidget *field, const QString &text) {
        setTip(field, text);
        if (QWidget *label = form->labelForField(field))
            setTip(label, text);
    };
    const auto rowTip = [](QFormLayout *form, QLayout *row, QWidget *field, const QString &text) {
        setTip(field, text);
        if (QWidget *label = form->labelForField(row))
            setTip(label, text);
    };
    setTip(listBox, tr("Each profile is a complete set of the settings on the right. "
                      "Choose the one to use at the bottom of the main window."));
    setTip(addBtn, tr("Add a new, empty profile."));
    setTip(dupBtn, tr("Add a copy of the selected profile, for example to use the same server with a "
                      "different reasoning effort."));
    setTip(m_removeBtn, tr("Remove the selected profile. Your chats are kept."));
    tip(fl, m_name, tr("Any name you like. It is shown in the profile list of the main window and has to be unique."));
    tip(fl, m_baseUrl, tr("Address of the server's OpenAI-compatible API. It usually ends in /v1.\n"
                          "llm-penpal adds /chat/completions and /models itself."));
    rowTip(fl, keyRow, m_apiKey, tr("The key or token you got from the provider. Leave it empty if the server "
                                    "does not need one, as is usual for a local llama.cpp.\n"
                                    "The key is stored unencrypted in the config file. To avoid that, enter env:NAME. "
                                    "The key is then read from the environment variable NAME."));
    setTip(showKey, tr("Show the key instead of dots."));
    rowTip(fl, modelRow, m_model, tr("Name of the model, exactly as the server calls it. "
                                     "\"Test / fetch models\" fills the list with the available names.\n"
                                     "If empty, the server chooses. This works with llama.cpp, "
                                     "but most providers need a name."));
    setTip(fetchBtn, tr("Ask the server for its models, with the address and key entered here. "
                        "This also shows whether both are correct. It does not use any tokens."));
    tip(fl, m_effort, tr("How much the model thinks before it answers. More thinking can give better answers, "
                         "but takes longer and uses more tokens.\n"
                         "The allowed values depend on the model, for example low, high or max. "
                         "Look them up in the provider's documentation.\n"
                         "Warning: a value the model does not support does not always cause an error. The server may "
                         "silently ignore it or use a different one, even the highest. "
                         "\"medium\" can then mean the most thinking instead of a medium amount.\n"
                         "If empty, the server uses the model's default. This can also be the highest, "
                         "but it should at least work.\n"
                         "Protocol: sent as \"reasoning_effort\"."));
    tip(fl, m_systemPrompt, tr("Instructions the model gets before the chat, for example:\n"
                               "If possible, answer in at most 200 words. If you cannot fit all the information, "
                               "name the subjects on which you can elaborate. Expect the user to ask "
                               "if this information is desired.\n"
                               "They are sent with every request but not stored in the chat, "
                               "so a change also affects existing chats."));
    setTip(m_streamUsage, tr("Models count text in tokens, which are pieces of words. Providers charge by them, "
                             "and a model can only handle a limited number at once.\n"
                             "With this on, llm-penpal asks the server to report the number of tokens after each answer "
                             "and shows it at the bottom of the main window. This does not change the answers "
                             "or what they cost.\n"
                             "Turn it off only if a server reports an error about stream_options.\n"
                             "Protocol: sends \"stream_options\": {\"include_usage\": true} and reads \"usage\" "
                             "from the response."));
    setTip(m_autoContinue, tr("If an answer breaks off because of a lost connection or a token limit, continue it "
                              "automatically until it is finished. When this is off, you can do the same with the "
                              "\"Continue answer\" button.\n"
                              "Each continuation sends the chat and the text so far again, which counts as input tokens.\n"
                              "This works with vLLM and recent versions of llama.cpp. Other servers may start the "
                              "answer over in the middle of the text.\n"
                              "Protocol: the text so far is sent as the last message, with the role \"assistant\", "
                              "together with \"continue_final_message\": true and "
                              "\"add_generation_prompt\": false. The button sends the same."));
    setTip(m_sendThinking, tr("Normally the model only sees the text of its earlier answers in a chat. "
                              "With this on, it also sees what it thought before them.\n"
                              "Some models are made for this and can give better answers in longer chats. "
                              "Others ignore the old thinking. The provider's documentation may say more.\n"
                              "This uses many more input tokens, often twice as many or more, "
                              "and long chats reach the model's limit sooner.\n"
                              "Protocol: adds \"reasoning\" to the earlier messages with the role \"assistant\". "
                              "Servers that use a different name may ignore it or report an error."));
    setTip(m_confirmDelete, tr("Deleted chats do not go to the trash, they cannot be restored."));
    rowTip(gl, dirRow, m_sessionsDir, tr("Your chats are stored here, one file per chat.\n"
                                         "If you change the directory, existing chats are not moved. "
                                         "llm-penpal then shows the chats it finds in the new one."));
    setTip(browse, tr("Choose a directory."));
    setTip(reset, tr("Use the default directory: %1").arg(AppConfig::defaultSessionsDir()));
    tip(gl, cfgPath, tr("All settings in this window are stored in this file. Right-click to copy the path."));
    setTip(buttons->button(QDialogButtonBox::Ok), tr("Save all changes, in all profiles."));
    setTip(buttons->button(QDialogButtonBox::Cancel), tr("Discard all changes made in this window."));

    for (const Profile &p : m_config.profiles)
        m_list->addItem(p.name);
    connect(m_list, &QListWidget::currentRowChanged, this, [this](int row) {
        storeProfile(m_row);
        loadProfile(row);
    });
    connect(m_name, &QLineEdit::textEdited, this, [this](const QString &t) {
        if (QListWidgetItem *it = m_list->item(m_row))
            it->setText(t);
    });
    connect(addBtn, &QPushButton::clicked, this, [this] { addProfile(false); });
    connect(dupBtn, &QPushButton::clicked, this, [this] { addProfile(true); });
    connect(m_removeBtn, &QPushButton::clicked, this, &SettingsDialog::removeProfile);

    const int active = m_config.activeIndex();
    if (active >= 0)
        m_list->setCurrentRow(active);
    else
        loadProfile(-1);
}

void SettingsDialog::loadProfile(int row)
{
    m_row = row;
    const bool valid = row >= 0 && row < m_config.profiles.size();
    m_form->setEnabled(valid);
    m_removeBtn->setEnabled(valid);
    const Profile p = valid ? m_config.profiles[row] : Profile{};
    m_name->setText(p.name);
    m_baseUrl->setText(p.baseUrl);
    m_apiKey->setText(p.apiKey);
    m_model->clear();
    m_model->setEditText(p.model);
    m_effort->setText(p.reasoningEffort);
    m_systemPrompt->setPlainText(p.systemPrompt);
    m_streamUsage->setChecked(p.streamUsage);
    m_autoContinue->setChecked(p.autoContinue);
    m_sendThinking->setChecked(p.sendThinking);
    m_testResult->clear();
}

Profile SettingsDialog::profileFromFields() const
{
    Profile p;
    p.name = m_name->text().trimmed();
    p.baseUrl = m_baseUrl->text().trimmed();
    p.apiKey = m_apiKey->text().trimmed();
    p.model = m_model->currentText().trimmed();
    p.reasoningEffort = m_effort->text().trimmed();
    p.systemPrompt = m_systemPrompt->toPlainText();
    p.streamUsage = m_streamUsage->isChecked();
    p.autoContinue = m_autoContinue->isChecked();
    p.sendThinking = m_sendThinking->isChecked();
    return p;
}

void SettingsDialog::storeProfile(int row)
{
    if (row < 0 || row >= m_config.profiles.size())
        return;
    const QString oldName = m_config.profiles[row].name;
    m_config.profiles[row] = profileFromFields();
    if (m_config.activeProfile == oldName)
        m_config.activeProfile = m_config.profiles[row].name;
}

void SettingsDialog::addProfile(bool duplicate)
{
    storeProfile(m_row);
    Profile p;
    if (duplicate && m_row >= 0) {
        p = m_config.profiles[m_row];
        p.name += tr(" (copy)");
    } else {
        p.name = tr("New profile");
    }
    m_config.profiles.append(p);
    m_list->addItem(p.name);
    m_row = -1; // already stored; don't store again on row change
    m_list->setCurrentRow(m_list->count() - 1);
    m_name->setFocus();
    m_name->selectAll();
}

void SettingsDialog::removeProfile()
{
    const int row = m_row;
    if (row < 0)
        return;
    if (QMessageBox::question(this, tr("Remove profile"),
                              tr("Remove profile \"%1\"?").arg(m_config.profiles[row].name))
        != QMessageBox::Yes)
        return;
    m_row = -1;
    m_config.profiles.removeAt(row);
    delete m_list->takeItem(row);
    loadProfile(m_list->currentRow());
}

void SettingsDialog::setTestResult(const QString &text, bool ok)
{
    QPalette p = m_testResult->palette();
    p.setColor(QPalette::WindowText, ok ? palette().color(QPalette::WindowText) : QColor(200, 30, 30));
    m_testResult->setPalette(p);
    m_testResult->setText(text);
}

void SettingsDialog::fetchModels()
{
    if (m_modelsReply) {
        QNetworkReply *old = m_modelsReply;
        m_modelsReply.clear();
        old->abort();
    }
    const Profile p = profileFromFields();
    const QString problem = ChatClient::checkBaseUrl(p);
    if (!problem.isEmpty()) {
        setTestResult(problem, false);
        return;
    }
    setTestResult(tr("Connecting…"), true);
    QNetworkReply *r = ChatClient::requestModels(&m_nam, p);
    m_modelsReply = r;
    connect(r, &QNetworkReply::finished, this, [this, r] {
        r->deleteLater();
        const QByteArray body = r->readAll();
        const int status = r->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        if (m_modelsReply != r)
            return; // superseded
        m_modelsReply.clear();
        if (r->error() != QNetworkReply::NoError || status >= 400) {
            setTestResult(ChatClient::describeError(r, body), false);
            return;
        }
        const QStringList ids = ChatClient::parseModelList(body);
        const QString cur = m_model->currentText();
        m_model->clear();
        m_model->addItems(ids);
        m_model->setEditText(cur);
        QString msg = tr("Connection OK. %n model(s) available.", nullptr, int(ids.size()));
        if (!cur.isEmpty() && !ids.isEmpty() && !ids.contains(cur))
            msg += QLatin1Char('\n')
                   + tr("Note: \"%1\" is not in the server's model list (it may still be a valid alias).").arg(cur);
        setTestResult(msg, true);
    });
}

void SettingsDialog::accept()
{
    storeProfile(m_row);
    QSet<QString> names;
    for (int i = 0; i < m_config.profiles.size(); ++i) {
        const Profile &p = m_config.profiles[i];
        QString problem;
        if (p.name.isEmpty())
            problem = tr("Every profile needs a name.");
        else if (names.contains(p.name))
            problem = tr("The profile name \"%1\" is used twice.").arg(p.name);
        if (!problem.isEmpty()) {
            m_list->setCurrentRow(i);
            QMessageBox::warning(this, tr("Settings"), problem);
            return;
        }
        names.insert(p.name);
    }
    if (!names.contains(m_config.activeProfile))
        m_config.activeProfile = m_config.profiles.isEmpty() ? QString() : m_config.profiles.first().name;
    m_config.confirmDelete = m_confirmDelete->isChecked();
    m_config.sessionsDir = m_sessionsDir->text().trimmed();
    if (m_config.sessionsDir.isEmpty())
        m_config.sessionsDir = AppConfig::defaultSessionsDir();
    QDialog::accept();
}
