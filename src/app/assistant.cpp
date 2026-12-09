// SPDX-License-Identifier: Apache-2.0
#include "app/assistant.h"

#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QKeyEvent>
#include <QLabel>
#include <QLocalServer>
#include <QLocalSocket>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalBlocker>
#include <QSettings>
#include <QStackedWidget>
#include <QStandardPaths>
#include <QTextBrowser>
#include <QToolButton>
#include <QRegularExpression>
#include <QUuid>
#include <QVersionNumber>
#include <QVBoxLayout>

#include <algorithm>
#include <functional>

#include "app/drawing_export.h"
#include "app/selection.h"
#include "app/session.h"
#include "core/naming.h"
#include "lvd/version.h"
#include "mcp/agent_session.h"
#include "mcp/drawing_tools.h"
#include "mcp/harness_tools.h"
#include "mcp/server.h"

namespace lvd::app {

namespace {

QString qs(const std::string& s) {
    return QString::fromStdString(s);
}

constexpr int kMaxLineBytes = 16 << 20;

// The session's documents as the MCP tools see them (AI-06): no saving, the user saves.
class AppWorkspace final : public mcp::Workspace {
public:
    explicit AppWorkspace(Session& s) : m_session(s) {}
    const lib::Library& library() const override { return m_session.library(); }
    const core::Project* project() const override { return m_session.project(); }
    std::vector<std::string> harnessNames() const override {
        std::vector<std::string> out;
        for (int i = 0; i < m_session.harnessCount(); ++i) out.push_back(nameOf(i));
        return out;
    }
    core::Result<core::HarnessDocument*> document(const std::string& name) override {
        if (!m_session.isOpen()) return core::fail(core::ErrorCode::NotFound, "no project is open in lvdHarness");
        if (name.empty()) return m_session.current();
        for (int i = 0; i < m_session.harnessCount(); ++i) {
            const core::HarnessDocument* d = m_session.harness(i);
            const std::filesystem::path& f = m_session.harnessFile(i);
            if (nameOf(i) == name || d->harness().info.partNumber == name || f.stem().string() == name || f.filename().string() == name)
                return m_session.harness(i);
        }
        return core::fail(core::ErrorCode::NotFound, "no harness \"" + name + "\"");
    }
    core::Result<std::string> changed(core::HarnessDocument&) override {
        return std::string("The change is in the document open in lvdHarness (not saved yet).");
    }
    std::filesystem::path folder() const override {
        if (!m_session.projectFile().empty()) return m_session.projectFile().parent_path();
        if (m_session.harnessCount() > 0) return m_session.harnessFile(0).parent_path();
        return {};
    }
    core::Result<std::string> createHarness(const std::string& fileName) override {
        if (auto r = m_session.addHarness(QString::fromStdString(fileName)); !r) return std::unexpected(r.error());
        return nameOf(m_session.harnessCount() - 1);
    }
    core::Result<std::string> setUnits(std::vector<core::Unit> units) override {
        if (auto r = m_session.setUnits(std::move(units)); !r) return std::unexpected(r.error());
        return std::string("The change is in the project open in lvdHarness (not saved yet).");
    }
    core::Result<std::filesystem::path> projectLibraryDir() override { return m_session.projectLibraryDir(); }
    core::Result<void> reloadLibrary() override {
        m_session.reloadLibrary();
        return {};
    }

private:
    std::string nameOf(int i) const {
        const core::HarnessDocument* d = m_session.harness(i);
        return d->harness().info.title.empty() ? m_session.harnessFile(i).stem().string() : d->harness().info.title;
    }
    Session& m_session;
};

QJsonObject objectOf(const QByteArray& line) {
    if (line.size() > kMaxLineBytes) return {};
    const QJsonDocument doc = QJsonDocument::fromJson(line);
    return doc.isObject() ? doc.object() : QJsonObject{};
}

QString toolName(QString name) {
    // Claude Code names MCP tools mcp__<server>__<tool>.
    if (name.startsWith("mcp__")) name = name.section("__", 2);
    return name;
}

}  // namespace

// ---- bridge -------------------------------------------------------------------------------------------------------

AssistantBridge::AssistantBridge(Session& session, Selection& selection, QObject* parent)
    : QObject(parent), m_session(session), m_selection(selection) {
    m_workspace = std::make_unique<AppWorkspace>(session);
    m_server = std::make_unique<mcp::Server>("lvdharness", LVD_VERSION_FULL, mcp::harnessInstructions());
    mcp::addHarnessTools(*m_server, *m_workspace);
    // AI-07: the drawings of the open documents; files only into the project folder.
    m_renderer = sessionDrawingRenderer(session);
    mcp::addDrawingTools(*m_server, *m_workspace, *m_renderer, [this]() -> std::filesystem::path {
        if (!m_session.projectFile().empty()) return m_session.projectFile().parent_path();
        if (m_session.harnessCount() > 0) return m_session.harnessFile(0).parent_path();
        return {};
    });
    // The selection of the user, so "these wires" means something.
    m_server->addTool({"get_selection", mcp::kSelectionToolDescription, mcp::schemaObject({}),
                       true, [this](const core::Json&) -> core::Result<std::string> {
                           core::HarnessDocument* doc = m_session.current();
                           if (!doc) return core::fail(core::ErrorCode::NotFound, "no project is open in lvdHarness");
                           const core::Harness& h = doc->harness();
                           std::string names;
                           // The objects selected after the agent's own change are not the user's selection.
                           const bool agents = !m_highlight.empty() && m_selection.ids() == m_highlight;
                           for (const core::Id& id : agents ? std::vector<core::Id>{} : m_selection.ids()) {
                               std::string n;
                               if (const auto* c = core::findById(h.connectors, id)) n = c->refdes;
                               else if (const auto* w = core::findById(h.wires, id)) n = w->name;
                               else if (const auto* c2 = core::findById(h.cables, id)) n = c2->name;
                               else if (const auto* s = core::findById(h.splices, id)) n = s->name;
                               else if (const auto* t = core::findById(h.terminals, id)) n = t->name;
                               else if (const auto* p = core::findById(h.components, id)) n = p->name;
                               else if (const auto* g = core::findById(h.segments, id)) n = g->name;
                               if (!n.empty()) names += (names.empty() ? "" : ", ") + n;
                           }
                           const std::string title = h.info.title.empty() ? h.info.partNumber : h.info.title;
                           return "Current harness: " + title + "\nSelected: " + (names.empty() ? std::string("nothing") : names);
                       }});
}

AssistantBridge::~AssistantBridge() {
    withdraw();
}

bool AssistantBridge::start() {
    if (isListening()) return true;
    m_token = QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_listener = new QLocalServer(this);
    m_listener->setSocketOptions(QLocalServer::UserAccessOption);  // only this user's processes
    const QString name = "lvdharness-" + QUuid::createUuid().toString(QUuid::WithoutBraces);
    if (!m_listener->listen(name)) {
        m_error = m_listener->errorString();
        delete m_listener;
        m_listener = nullptr;
        return false;
    }
    connect(m_listener, &QLocalServer::newConnection, this, &AssistantBridge::accept);
    return true;
}

bool AssistantBridge::isListening() const {
    return m_listener && m_listener->isListening();
}

QString AssistantBridge::address() const {
    return m_listener ? m_listener->fullServerName() : QString();
}

void AssistantBridge::accept() {
    while (QLocalSocket* s = m_listener->nextPendingConnection()) {
        m_buffers.insert(s, {});
        m_authorised.insert(s, false);
        connect(s, &QLocalSocket::readyRead, this, [this, s] { read(s); });
        connect(s, &QLocalSocket::disconnected, this, [this, s] {
            m_buffers.remove(s);
            m_authorised.remove(s);
            s->deleteLater();
        });
        if (s->bytesAvailable() > 0) read(s);
    }
}

void AssistantBridge::read(QLocalSocket* s) {
    if (!m_buffers.contains(s)) return;
    QByteArray& buf = m_buffers[s];
    buf += s->readAll();
    if (buf.size() > kMaxLineBytes) {  // hostile or broken peer (AI-05)
        s->abort();
        return;
    }
    for (qsizetype nl = buf.indexOf('\n'); nl >= 0; nl = buf.indexOf('\n')) {
        QByteArray line = buf.left(nl);
        buf.remove(0, nl + 1);
        if (line.endsWith('\r')) line.chop(1);
        if (!m_authorised.value(s)) {
            if (QString::fromUtf8(line) != m_token) {
                s->abort();
                return;
            }
            m_authorised[s] = true;
            s->write("ok\n");
            continue;
        }
        s->write(callTool(line));
        s->write("\n");
    }
}

QByteArray AssistantBridge::callTool(const QByteArray& line) {
    const QJsonObject req = objectOf(line);
    const bool isCall = req.value("method").toString() == "tools/call";
    if (isCall) emit toolCalled(req.value("params").toObject().value("name").toString());
    // AI-12: what the call adds or changes on the current harness is selected afterwards, so the views show it.
    std::vector<core::Id> changed;
    core::HarnessDocument* doc = isCall ? m_session.current() : nullptr;
    const int observer = doc ? doc->addObserver([&changed](std::span<const core::Change> changes) {
        for (const core::Change& c : changes) {
            if (c.type == core::ChangeType::Removed || c.id.empty()) continue;
            if (c.kind == core::EntityKind::Info || c.kind == core::EntityKind::Waiver || c.kind == core::EntityKind::Item) continue;
            if (std::find(changed.begin(), changed.end(), c.id) == changed.end()) changed.push_back(c.id);
        }
    })
                             : 0;
    const auto reply = m_server->handle(std::string_view(line.constData(), static_cast<std::size_t>(line.size())));
    if (doc) doc->removeObserver(observer);
    if (!changed.empty() && m_session.current() == doc) {
        m_highlight = changed;
        m_selection.set(std::move(changed), this);
    }
    return reply ? QByteArray::fromStdString(*reply) : QByteArray();
}

bool AssistantBridge::publish() {
    if (!start()) return false;
    mcp::AgentSession info;
    info.address = address().toStdString();
    info.token = m_token.toStdString();
    info.pid = QCoreApplication::applicationPid();
    if (auto r = mcp::writeAgentSession(mcp::agentSessionFile(), info); !r) {
        m_error = QString::fromStdString(r.error().message);
        return false;
    }
    m_published = true;
    return true;
}

void AssistantBridge::withdraw() {
    if (!m_published) return;
    mcp::removeAgentSession(mcp::agentSessionFile(), m_token.toStdString());
    m_published = false;
}

// ---- agents -------------------------------------------------------------------------------------------------------

namespace {

#ifdef Q_OS_WIN
const QString kExe = QStringLiteral(".exe");
#else
const QString kExe;
#endif

// The version in a folder name such as "anthropic.claude-code-2.1.337-win32-x64" or "2.1.334".
QVersionNumber versionIn(const QString& name) {
    static const QRegularExpression re(QStringLiteral("(\\d+(?:\\.\\d+)+)"));
    const QRegularExpressionMatch m = re.match(name);
    return m.hasMatch() ? QVersionNumber::fromString(m.captured(1)) : QVersionNumber();
}

// Files `relative` (may hold one '*' folder level) under the folders of `parent` matching `pattern`, newest first.
QStringList newestUnder(const QString& parent, const QString& pattern, const QStringList& relatives) {
    struct Hit {
        QVersionNumber version;
        QString path;
    };
    std::vector<Hit> hits;
    const QDir dir(parent);
    if (parent.isEmpty() || !dir.exists()) return {};
    for (const QFileInfo& info : dir.entryInfoList({pattern}, QDir::Dirs | QDir::NoDotAndDotDot)) {
        const QDir d(info.absoluteFilePath());
        for (const QString& rel : relatives) {
            if (const qsizetype star = rel.indexOf('*'); star >= 0) {
                // one folder level of any name (the Claude desktop app keeps a hash folder there)
                const QDir sub(d.absoluteFilePath(rel.left(star)));
                for (const QString& s : sub.entryList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                    const QString f = sub.absoluteFilePath(s + rel.mid(star + 1));
                    if (QFileInfo(f).isFile()) hits.push_back({versionIn(info.fileName()), QDir::toNativeSeparators(f)});
                }
            } else if (const QString f = d.absoluteFilePath(rel); QFileInfo(f).isFile()) {
                hits.push_back({versionIn(info.fileName()), QDir::toNativeSeparators(f)});
            }
        }
    }
    std::stable_sort(hits.begin(), hits.end(), [](const Hit& a, const Hit& b) { return b.version < a.version; });
    QStringList out;
    for (const Hit& h : hits) out << h.path;
    return out;
}

}  // namespace

QStringList agentLocations(const QString& id, const QString& home, const QString& localAppData, const QString& appData) {
    QStringList out;
    auto file = [&out](const QString& f) {
        if (!f.isEmpty() && QFileInfo(f).isFile()) out << QDir::toNativeSeparators(f);
    };
    const QString h = home.isEmpty() ? QString() : home + '/';
    if (!h.isEmpty()) file(h + ".local/bin/" + id + kExe);  // native installer
    if (!appData.isEmpty()) file(appData + "/npm/" + id + ".cmd");  // npm install -g (Windows)
    if (!h.isEmpty()) {
        file(h + ".npm-global/bin/" + id);  // npm with a user prefix (Linux)
        if (id == "claude") file(h + ".claude/local/" + id + kExe);  // older local install
    }
    // Copies bundled with the editor extensions and the desktop app, newest version first.
    QStringList bundled;
    for (const char* editor : {".vscode", ".vscode-insiders", ".cursor", ".windsurf"}) {
        if (h.isEmpty()) break;
        const QString ext = h + editor + "/extensions";
        if (id == "claude") bundled << newestUnder(ext, "anthropic.claude-code-*", {"resources/native-binary/claude" + kExe});
        else if (id == "codex")
            bundled << newestUnder(ext, "openai.chatgpt-*", {"bin/windows-x86_64/codex.exe", "bin/linux-x86_64/codex"});
    }
    if (id == "claude") {
        if (!localAppData.isEmpty()) {
            const QDir data(localAppData + "/Claude-Data");  // Claude desktop app (Microsoft Store package)
            for (const QString& p : data.entryList(QDir::Dirs | QDir::NoDotAndDotDot))
                bundled << newestUnder(data.absoluteFilePath(p + "/claude-code"), "*", {"*/claude.exe", "claude.exe"});
        }
        if (!appData.isEmpty()) bundled << newestUnder(appData + "/Claude/claude-code", "*", {"claude.exe", "*/claude.exe"});
    }
    // One list across editors and the app, by version.
    std::stable_sort(bundled.begin(), bundled.end(), [](const QString& a, const QString& b) {
        auto v = [](const QString& p) {
            for (QString part : QDir::fromNativeSeparators(p).split('/', Qt::SkipEmptyParts))
                if (const QVersionNumber n = versionIn(part); !n.isNull() && part.contains('.')) return n;
            return QVersionNumber();
        };
        return v(b) < v(a);
    });
    out << bundled;
    out.removeDuplicates();
    return out;
}

std::vector<AgentInfo> detectAgents() {
    const QString home = QDir::homePath();
    const QString local = qEnvironmentVariable("LOCALAPPDATA");
    const QString roaming = qEnvironmentVariable("APPDATA");
    auto find = [&](const QString& id) {
        if (const QString p = QStandardPaths::findExecutable(id); !p.isEmpty()) return p;
        const QStringList more = agentLocations(id, home, local, roaming);
        return more.isEmpty() ? QString() : more.first();
    };
    std::vector<AgentInfo> out;
    if (const QString p = find("claude"); !p.isEmpty())
        out.push_back({"claude", QStringLiteral("Claude Code"), p, AgentInfo::Format::Claude, {}});
    if (const QString p = find("codex"); !p.isEmpty())
        out.push_back({"codex", QStringLiteral("Codex"), p, AgentInfo::Format::Codex, {}});
    return out;
}

std::vector<AgentEvent> parseClaudeLine(const QByteArray& line) {
    std::vector<AgentEvent> out;
    const QJsonObject o = objectOf(line);
    const QString type = o.value("type").toString();
    if (type == "system" && o.value("subtype").toString() == "init") {
        if (const QString sid = o.value("session_id").toString(); !sid.isEmpty()) out.push_back({AgentEvent::Kind::Session, sid});
    } else if (type == "assistant") {
        for (const QJsonValue& v : o.value("message").toObject().value("content").toArray()) {
            const QJsonObject c = v.toObject();
            const QString ct = c.value("type").toString();
            if (ct == "text" && !c.value("text").toString().isEmpty()) out.push_back({AgentEvent::Kind::Text, c.value("text").toString()});
            else if (ct == "tool_use") out.push_back({AgentEvent::Kind::Tool, toolName(c.value("name").toString())});
        }
    } else if (type == "result") {
        if (const QString sid = o.value("session_id").toString(); !sid.isEmpty()) out.push_back({AgentEvent::Kind::Session, sid});
        if (o.value("is_error").toBool() || (o.contains("subtype") && o.value("subtype").toString() != "success"))
            out.push_back({AgentEvent::Kind::Error, o.value("result").toString(o.value("subtype").toString())});
        else
            out.push_back({AgentEvent::Kind::Done, {}});
    }
    return out;
}

std::vector<AgentEvent> parseCodexLine(const QByteArray& line) {
    std::vector<AgentEvent> out;
    const QJsonObject o = objectOf(line);
    const QString type = o.value("type").toString();
    if (type == "thread.started") {
        if (const QString id = o.value("thread_id").toString(); !id.isEmpty()) out.push_back({AgentEvent::Kind::Session, id});
    } else if (type == "item.started" || type == "item.completed") {
        const QJsonObject item = o.value("item").toObject();
        const QString it = item.value("type").toString();
        if (type == "item.completed" && it == "agent_message" && !item.value("text").toString().isEmpty())
            out.push_back({AgentEvent::Kind::Text, item.value("text").toString()});
        else if (type == "item.started" && it == "mcp_tool_call")
            out.push_back({AgentEvent::Kind::Tool, item.value("tool").toString()});
    } else if (type == "turn.completed") {
        out.push_back({AgentEvent::Kind::Done, {}});
    } else if (type == "turn.failed") {
        out.push_back({AgentEvent::Kind::Error, o.value("error").toObject().value("message").toString(QStringLiteral("turn failed"))});
    } else if (type == "error") {
        out.push_back({AgentEvent::Kind::Error, o.value("message").toString()});
    } else if (o.contains("msg")) {  // the older event format
        const QJsonObject m = o.value("msg").toObject();
        const QString mt = m.value("type").toString();
        if (mt == "agent_message") out.push_back({AgentEvent::Kind::Text, m.value("message").toString()});
        else if (mt == "mcp_tool_call_begin") out.push_back({AgentEvent::Kind::Tool, m.value("invocation").toObject().value("tool").toString()});
        else if (mt == "session_configured") out.push_back({AgentEvent::Kind::Session, m.value("session_id").toString()});
        else if (mt == "task_complete") out.push_back({AgentEvent::Kind::Done, {}});
        else if (mt == "error") out.push_back({AgentEvent::Kind::Error, m.value("message").toString()});
    }
    return out;
}

AgentCall agentCall(const AgentInfo& agent, const QString& prompt, const QString& context, const QString& cliPath,
                    const QString& address, const QString& token, const QString& sessionId, const QString& mcpConfigFile) {
    AgentCall c;
    c.program = agent.program;
    if (agent.id == "claude") {
        c.arguments = {"-p", "--output-format", "stream-json", "--verbose", "--mcp-config", mcpConfigFile, "--strict-mcp-config",
                       // Only the lvdHarness tools may change anything; no shell, no file edits, no web (AI-06).
                       "--allowedTools", "mcp__lvdharness", "--disallowedTools", "Bash,Edit,Write,MultiEdit,NotebookEdit,WebFetch,WebSearch",
                       "--append-system-prompt", context};
        if (!sessionId.isEmpty()) c.arguments << "--resume" << sessionId;
        c.input = prompt.toUtf8();
    } else if (agent.id == "codex") {
        // TOML literal strings ('...'): no escapes, so Windows paths pass as they are.
        auto lit = [](const QString& s) { return "'" + s + "'"; };
        c.arguments = {"exec"};
        if (!sessionId.isEmpty()) c.arguments << "resume" << sessionId;
        c.arguments << "--json" << "--skip-git-repo-check" << "--sandbox" << "read-only"
                    << "-c" << "mcp_servers.lvdharness.command=" + lit(cliPath)
                    << "-c" << "mcp_servers.lvdharness.args=[" + lit("mcp") + "," + lit("--connect") + "," + lit(address) + "," + lit("--token") + "," + lit(token) + "]"
                    << "-";
        c.input = (context + "\n\n" + prompt).toUtf8();
    } else {
        c.arguments = agent.extraArgs;
        c.input = prompt.toUtf8();
    }
    return c;
}

// ---- panel --------------------------------------------------------------------------------------------------------

namespace {

// Ctrl+Enter sends.
class PromptEdit final : public QPlainTextEdit {
public:
    std::function<void()> onSend;
    using QPlainTextEdit::QPlainTextEdit;

protected:
    void keyPressEvent(QKeyEvent* e) override {
        if ((e->key() == Qt::Key_Return || e->key() == Qt::Key_Enter) && (e->modifiers() & Qt::ControlModifier)) {
            if (onSend) onSend();
            return;
        }
        QPlainTextEdit::keyPressEvent(e);
    }
};

}  // namespace

AssistantPanel::AssistantPanel(Session& session, Selection& selection, QWidget* parent)
    : QWidget(parent), m_session(session), m_selection(selection), m_bridge(std::make_unique<AssistantBridge>(session, selection)) {
    auto* outer = new QVBoxLayout(this);
    outer->setContentsMargins(4, 4, 4, 4);
    m_pages = new QStackedWidget(this);
    outer->addWidget(m_pages);

    // Off: what it does and what it sends where (AI-01).
    auto* off = new QWidget(m_pages);
    auto* ol = new QVBoxLayout(off);
    auto* intro = new QLabel(tr("The assistant lets an AI agent you have installed (Claude Code or Codex) read and change the open "
                                "harness: you ask in plain words, it uses the lvdHarness tools, and every change undoes in one step.\n\n"
                                "lvdHarness itself makes no network connection, but the agent sends what it reads of the project to its "
                                "provider, under your account."),
                             off);
    intro->setWordWrap(true);
    auto* enable = new QPushButton(tr("Turn On the Assistant..."), off);
    enable->setObjectName("assistantEnable");
    connect(enable, &QPushButton::clicked, this, &AssistantPanel::askToEnable);
    ol->addWidget(intro);
    ol->addWidget(enable);
    ol->addStretch();
    m_pages->addWidget(off);

    // On: the chat.
    auto* on = new QWidget(m_pages);
    auto* cl = new QVBoxLayout(on);
    cl->setContentsMargins(0, 0, 0, 0);
    auto* top = new QHBoxLayout;
    m_agentBox = new QComboBox(on);
    m_agentBox->setObjectName("assistantAgent");
    m_agentBox->setToolTip(tr("The agent tool that answers"));
    auto* rescan = new QToolButton(on);
    rescan->setText(QStringLiteral("↻"));
    rescan->setToolTip(tr("Look for agent tools again"));
    connect(rescan, &QToolButton::clicked, this, &AssistantPanel::refreshAgents);
    m_new = new QPushButton(tr("New Conversation"), on);
    connect(m_new, &QPushButton::clicked, this, &AssistantPanel::newConversation);
    top->addWidget(m_agentBox, 1);
    top->addWidget(rescan);
    top->addWidget(m_new);
    cl->addLayout(top);
    m_view = new QTextBrowser(on);
    m_view->setObjectName("assistantTranscript");
    m_view->setOpenExternalLinks(false);  // NFR-04: no link opens anything from here
    m_view->setMinimumHeight(140);
    cl->addWidget(m_view, 1);
    m_status = new QLabel(on);
    m_status->setWordWrap(true);
    cl->addWidget(m_status);
    auto* input = new PromptEdit(on);
    input->setObjectName("assistantInput");
    input->setPlaceholderText(tr("Ask the assistant (Ctrl+Enter sends)"));
    input->setMaximumHeight(90);
    input->onSend = [this] { sendTyped(); };
    m_input = input;
    cl->addWidget(m_input);
    auto* buttons = new QHBoxLayout;
    m_send = new QPushButton(tr("Send"), on);
    m_send->setObjectName("assistantSend");
    m_stop = new QPushButton(tr("Stop"), on);
    m_stop->setObjectName("assistantStop");
    connect(m_send, &QPushButton::clicked, this, &AssistantPanel::sendTyped);
    connect(m_stop, &QPushButton::clicked, this, &AssistantPanel::stop);
    buttons->addStretch();
    buttons->addWidget(m_stop);
    buttons->addWidget(m_send);
    cl->addLayout(buttons);
    // AI-12: Claude Code (or another agent) started outside lvdHarness, in a terminal or an editor.
    auto* external = new QHBoxLayout;
    m_external = new QCheckBox(tr("Let agents started outside lvdHarness connect"), on);
    m_external->setObjectName("assistantExternal");
    m_external->setToolTip(tr("Claude Code in a terminal or an editor works on the documents open here, through "
                              "lvdharness-cli mcp --connect auto. Only your user account can connect."));
    m_register = new QPushButton(tr("Add to Claude Code"), on);
    m_register->setObjectName("assistantRegister");
    m_register->setToolTip(tr("Registers lvdHarness in Claude Code for your user, once: Claude Code then finds it by "
                              "itself in every folder."));
    connect(m_external, &QCheckBox::toggled, this, &AssistantPanel::setExternalAgentsAllowed);
    connect(m_register, &QPushButton::clicked, this, &AssistantPanel::registerWithClaudeCode);
    external->addWidget(m_external, 1);
    external->addWidget(m_register);
    cl->addLayout(external);
    m_pages->addWidget(on);

    connect(m_bridge.get(), &AssistantBridge::toolCalled, this, [this](const QString& name) {
        m_status->setText(tr("Using %1...").arg(name));
    });
    m_pages->setCurrentIndex(assistantOn() ? 1 : 0);
    if (assistantOn()) refreshAgents();
    {
        const QSignalBlocker block(m_external);
        m_external->setChecked(externalAgentsAllowed());
    }
    if (assistantOn() && externalAgentsAllowed()) setExternalAgentsAllowed(true);
    updateState();
}

AssistantPanel::~AssistantPanel() {
    if (m_process) {
        m_process->disconnect(this);
        m_process->kill();
        m_process->waitForFinished(2000);
    }
    if (!m_configFile.isEmpty()) QFile::remove(m_configFile);
}

bool AssistantPanel::assistantOn() const {
    return QSettings().value("assistant/enabled", false).toBool();
}

void AssistantPanel::setAssistantOn(bool on) {
    QSettings().setValue("assistant/enabled", on);
    m_pages->setCurrentIndex(on ? 1 : 0);
    if (on) refreshAgents();
    if (on && externalAgentsAllowed()) setExternalAgentsAllowed(true);
    if (!on) m_bridge->withdraw();
    updateState();
}

bool AssistantPanel::externalAgentsAllowed() const {
    return QSettings().value("assistant/external", false).toBool();
}

void AssistantPanel::setExternalAgentsAllowed(bool on) {
    QSettings().setValue("assistant/external", on);
    {
        const QSignalBlocker block(m_external);
        m_external->setChecked(on);
    }
    if (!on || !assistantOn()) {
        m_bridge->withdraw();
        updateState();
        return;
    }
    if (!m_bridge->publish())
        m_status->setText(tr("Agents outside lvdHarness cannot connect: %1").arg(m_bridge->errorString()));
    else
        m_status->setText(tr("Agents started outside lvdHarness can connect (lvdharness-cli mcp --connect auto)."));
    updateState();
}

bool AssistantPanel::registerWithClaudeCode() {
    if (m_registerProcess) return false;
    QString claude;
    for (const AgentInfo& a : m_agents)
        if (a.id == "claude") claude = a.program;
    if (claude.isEmpty()) {
        m_status->setText(tr("Claude Code was not found on this computer."));
        return false;
    }
    // Replace an older registration (another install folder), then add this one, for every folder of this user.
    const QStringList remove{"mcp", "remove", "--scope", "user", "lvdharness"};
    const QStringList add{"mcp", "add", "--scope", "user", "lvdharness", "--", cliPath(), "mcp", "--connect", "auto"};
    auto* p = new QProcess(this);
    m_registerProcess = p;
    p->setProcessChannelMode(QProcess::MergedChannels);
    m_status->setText(tr("Adding lvdHarness to Claude Code..."));
    connect(p, &QProcess::finished, this, [this, p, claude, add](int, QProcess::ExitStatus) {
        p->deleteLater();
        auto* q = new QProcess(this);
        m_registerProcess = q;
        q->setProcessChannelMode(QProcess::MergedChannels);
        connect(q, &QProcess::finished, this, [this, q](int code, QProcess::ExitStatus status) {
            const QString out = QString::fromUtf8(q->readAll()).trimmed();
            q->deleteLater();
            m_registerProcess = nullptr;
            if (status == QProcess::NormalExit && code == 0)
                m_status->setText(tr("lvdHarness is in Claude Code now. Start Claude Code anywhere and ask it to work on "
                                     "the open harness."));
            else
                m_status->setText(tr("Claude Code could not add lvdHarness: %1").arg(out.left(400)));
        });
        connect(q, &QProcess::errorOccurred, this, [this, q](QProcess::ProcessError e) {
            if (e != QProcess::FailedToStart) return;
            q->deleteLater();
            m_registerProcess = nullptr;
            m_status->setText(tr("Claude Code could not be started."));
        });
        q->start(claude, add);
    });
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        p->deleteLater();
        m_registerProcess = nullptr;
        m_status->setText(tr("Claude Code could not be started."));
    });
    p->start(claude, remove);
    return true;
}

void AssistantPanel::askToEnable() {
    const auto answer = QMessageBox::question(
        this, tr("Turn On the Assistant"),
        tr("The agent you choose will read the open harness (connectors, wires, signals, part numbers) and send it to its "
           "provider over the internet, under your account. lvdHarness itself still makes no connection.\n\nTurn the assistant on?"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::No);
    if (answer == QMessageBox::Yes) setAssistantOn(true);
}

void AssistantPanel::refreshAgents() {
    setAgents(detectAgents());
}

void AssistantPanel::setAgents(std::vector<AgentInfo> agents) {
    m_agents = std::move(agents);
    const QString previous = m_agentBox->currentData().toString();
    m_agentBox->clear();
    for (const AgentInfo& a : m_agents) m_agentBox->addItem(a.name, a.id);
    const QString wanted = previous.isEmpty() ? QSettings().value("assistant/agent").toString() : previous;
    if (const int i = m_agentBox->findData(wanted); i >= 0) m_agentBox->setCurrentIndex(i);
    if (m_agents.empty())
        m_status->setText(tr("No agent tool found on the PATH, in ~/.local/bin, in the npm folder, in the VS Code or Cursor "
                             "extensions or in the Claude desktop app. Install Claude Code (claude) or Codex (codex), then press %1.")
                              .arg(QStringLiteral("↻")));
    else
        m_status->clear();
    updateState();
}

QString AssistantPanel::cliPath() const {
    if (!m_cliPath.isEmpty()) return m_cliPath;
#ifdef Q_OS_WIN
    return QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/lvdharness-cli.exe");
#else
    return QCoreApplication::applicationDirPath() + "/lvdharness-cli";
#endif
}

bool AssistantPanel::isRunning() const {
    return m_process && m_process->state() != QProcess::NotRunning;
}

void AssistantPanel::updateState() {
    const bool running = isRunning();
    m_send->setEnabled(!running && !m_agents.empty());
    m_stop->setEnabled(running);
    m_agentBox->setEnabled(!running && !m_agents.empty());
    m_new->setEnabled(!running);
    const bool claude = std::any_of(m_agents.begin(), m_agents.end(), [](const AgentInfo& a) { return a.id == "claude"; });
    m_register->setEnabled(claude && !m_registerProcess);
}

QString AssistantPanel::context() const {
    QString text = QStringLiteral(
        "You are the AI assistant inside lvdHarness, a cable harness CAD. Read and change the harness only with the "
        "lvdharness MCP tools; never edit project files directly. get_selection tells what the user has selected. Answer "
        "briefly, in the language of the user.");
    if (core::HarnessDocument* doc = const_cast<Session&>(m_session).current()) {
        const core::HarnessInfo& info = doc->harness().info;
        text += "\nOpen harness: " + qs(info.title.empty() ? info.partNumber : info.title);
        text += QString(" (%1 connectors, %2 wires).").arg(doc->harness().connectors.size()).arg(doc->harness().wires.size());
    } else {
        text += "\nNo project is open.";
    }
    return text;
}

QString AssistantPanel::mcpConfigFile() {
    // Claude Code reads the MCP servers from a file; it carries the session token, so it lives in the temp folder of
    // this user and goes when the panel does.
    if (m_configFile.isEmpty()) m_configFile = QDir::temp().filePath("lvdharness-mcp-" + QUuid::createUuid().toString(QUuid::WithoutBraces) + ".json");
    QJsonObject server{{"command", cliPath()},
                       {"args", QJsonArray{"mcp", "--connect", m_bridge->address(), "--token", m_bridge->token()}}};
    QJsonObject root{{"mcpServers", QJsonObject{{"lvdharness", server}}}};
    QFile f(m_configFile);
    if (f.open(QIODevice::WriteOnly | QIODevice::Truncate)) f.write(QJsonDocument(root).toJson());
    return m_configFile;
}

void AssistantPanel::sendTyped() {
    const QString text = m_input->toPlainText().trimmed();
    if (text.isEmpty()) return;
    if (send(text)) m_input->clear();
}

bool AssistantPanel::send(const QString& text) {
    if (isRunning() || text.trimmed().isEmpty()) return false;
    const int index = m_agentBox->currentIndex();
    if (index < 0 || index >= static_cast<int>(m_agents.size())) {
        m_status->setText(tr("No agent tool to send to."));
        return false;
    }
    const AgentInfo& agent = m_agents[static_cast<std::size_t>(index)];
    QSettings().setValue("assistant/agent", agent.id);
    if (!m_bridge->start()) {
        m_status->setText(tr("The assistant cannot open its local connection: %1").arg(m_bridge->errorString()));
        return false;
    }
    if (m_sessionAgent != agent.id) m_sessionId.clear();  // another agent: a new conversation
    m_sessionAgent = agent.id;
    const AgentCall call = agentCall(agent, text, context(), cliPath(), m_bridge->address(), m_bridge->token(), m_sessionId,
                                     agent.id == "claude" ? mcpConfigFile() : QString());
    m_markdown += "\n\n**" + tr("You") + ":** " + text.toHtmlEscaped() + "\n\n";
    m_turnText.clear();
    m_turnFailed = false;
    m_stdout.clear();
    m_stderr.clear();
    auto* p = new QProcess(this);
    m_process = p;
    if (m_session.hasProject()) p->setWorkingDirectory(QString::fromStdWString(m_session.projectFile().parent_path().wstring()));
    connect(p, &QProcess::readyReadStandardOutput, this, &AssistantPanel::readOutput);
    connect(p, &QProcess::readyReadStandardError, this, [this, p] {
        m_stderr += p->readAllStandardError();
        if (m_stderr.size() > 65536) m_stderr = m_stderr.right(65536);
    });
    connect(p, &QProcess::finished, this, &AssistantPanel::finished);
    connect(p, &QProcess::errorOccurred, this, [this, p](QProcess::ProcessError e) {
        if (e != QProcess::FailedToStart) return;
        m_markdown += "\n\n*" + tr("%1 could not be started: %2").arg(p->program(), p->errorString()) + "*\n\n";
        render();
        p->deleteLater();
        updateState();
        emit turnFinished();
    });
    m_status->setText(tr("%1 is working...").arg(agent.name));
    p->start(call.program, call.arguments);  // asynchronous: the UI keeps running (UI-06)
    p->write(call.input);
    p->closeWriteChannel();
    render();
    updateState();
    return true;
}

void AssistantPanel::readOutput() {
    if (!m_process) return;
    m_stdout += m_process->readAllStandardOutput();
    const AgentInfo::Format format = [&] {
        for (const AgentInfo& a : m_agents)
            if (a.id == m_sessionAgent) return a.format;
        return AgentInfo::Format::Claude;
    }();
    for (qsizetype nl = m_stdout.indexOf('\n'); nl >= 0; nl = m_stdout.indexOf('\n')) {
        const QByteArray line = m_stdout.left(nl).trimmed();
        m_stdout.remove(0, nl + 1);
        if (line.isEmpty()) continue;
        for (const AgentEvent& e : format == AgentInfo::Format::Claude ? parseClaudeLine(line) : parseCodexLine(line)) handle(e);
    }
    if (m_stdout.size() > kMaxLineBytes) m_stdout.clear();
}

void AssistantPanel::handle(const AgentEvent& e) {
    switch (e.kind) {
        case AgentEvent::Kind::Text:
            m_turnText += (m_turnText.isEmpty() ? "" : "\n\n") + e.text;
            m_markdown += e.text + "\n\n";
            break;
        case AgentEvent::Kind::Tool:
            m_markdown += "<small>⚙ " + e.text.toHtmlEscaped() + "</small>\n\n";
            m_status->setText(tr("Using %1...").arg(e.text));
            break;
        case AgentEvent::Kind::Session: m_sessionId = e.text; break;
        case AgentEvent::Kind::Done: break;
        case AgentEvent::Kind::Error:
            m_turnFailed = true;
            m_markdown += "\n\n*" + tr("The agent reported an error: %1").arg(e.text.toHtmlEscaped()) + "*\n\n";
            break;
    }
    render();
}

void AssistantPanel::finished(int exitCode, QProcess::ExitStatus status) {
    readOutput();
    if (status == QProcess::CrashExit) {
        m_markdown += "\n\n*" + tr("Stopped.") + "*\n\n";
    } else if (exitCode != 0 && !m_turnFailed) {
        QString err = QString::fromUtf8(m_stderr).trimmed();
        if (err.size() > 600) err = "..." + err.right(600);
        m_markdown += "\n\n*" + tr("The agent stopped with exit code %1.").arg(exitCode) + (err.isEmpty() ? QString() : " " + err.toHtmlEscaped()) + "*\n\n";
    }
    m_status->clear();
    if (m_process) m_process->deleteLater();
    m_process = nullptr;
    render();
    updateState();
    emit turnFinished();
}

void AssistantPanel::stop() {
    if (isRunning()) m_process->kill();
}

void AssistantPanel::newConversation() {
    if (isRunning()) return;
    m_sessionId.clear();
    m_markdown.clear();
    render();
}

void AssistantPanel::render() {
    m_view->setMarkdown(m_markdown);
    m_view->verticalScrollBar()->setValue(m_view->verticalScrollBar()->maximum());
}

}  // namespace lvd::app
