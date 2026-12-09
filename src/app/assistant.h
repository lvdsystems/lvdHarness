// SPDX-License-Identifier: Apache-2.0
#pragma once
// AI assistant (SPEC AI-01, AI-06, D-15). lvdHarness opens no network connection: the panel starts an agent
// command-line tool the user installed (Claude Code, Codex) on a QProcess and connects it to the open documents
// through MCP. The agent starts `lvdharness-cli mcp --connect <socket>`, which relays to the AssistantBridge here:
// a local socket (named pipe / Unix socket, never TCP) serving the harness tools of src/mcp on the session's
// documents, so every change goes through core::HarnessDocument, shows at once in every view and undoes in one step.

#include <QByteArray>
#include <QHash>
#include <QPointer>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QWidget>

#include <memory>
#include <vector>

#include "core/harness.h"

class QCheckBox;
class QComboBox;
class QLabel;
class QLocalServer;
class QLocalSocket;
class QPlainTextEdit;
class QPushButton;
class QStackedWidget;
class QTextBrowser;

namespace lvd::mcp {
class DrawingRenderer;
class Server;
class Workspace;
}  // namespace lvd::mcp

namespace lvd::app {

class Session;
class Selection;

// ---- the MCP server inside the application ------------------------------------------------------------------------

class AssistantBridge : public QObject {
    Q_OBJECT

public:
    AssistantBridge(Session& session, Selection& selection, QObject* parent = nullptr);
    ~AssistantBridge() override;

    // Listens on a new local socket with a random name; false (see errorString()) when that fails.
    bool start();
    bool isListening() const;
    QString address() const;  // full socket name for `lvdharness-cli mcp --connect`
    QString token() const { return m_token; }
    QString errorString() const { return m_error; }
    mcp::Server& server() { return *m_server; }

    // AI-12: lets agents started outside lvdHarness connect: listens and writes the session file
    // (mcp::agentSessionFile()) that `lvdharness-cli mcp --connect auto` reads; withdraw() removes it.
    bool publish();
    void withdraw();
    bool isPublished() const { return m_published; }

    // Objects the agent added or changed in its last call on the current harness; they are selected so the views
    // show them, until the user selects something else (AI-12).
    const std::vector<core::Id>& agentChanges() const { return m_highlight; }

signals:
    void toolCalled(const QString& name);

private:
    void accept();
    void read(QLocalSocket* socket);
    QByteArray callTool(const QByteArray& line);

    Session& m_session;
    Selection& m_selection;
    std::unique_ptr<mcp::Workspace> m_workspace;
    std::unique_ptr<mcp::DrawingRenderer> m_renderer;  // AI-07
    std::unique_ptr<mcp::Server> m_server;
    QLocalServer* m_listener = nullptr;
    QString m_token;
    QString m_error;
    QHash<QLocalSocket*, QByteArray> m_buffers;
    QHash<QLocalSocket*, bool> m_authorised;
    bool m_published = false;
    std::vector<core::Id> m_highlight;
};

// ---- agent tools ------------------------------------------------------------------------------------------------

struct AgentInfo {
    enum class Format { Claude, Codex };
    QString id;       // "claude", "codex"; any other id runs `program` with `extraArgs` only (tests)
    QString name;     // shown in the list
    QString program;  // absolute path
    Format format = Format::Claude;
    QStringList extraArgs;
};

// The agent tools found, in a fixed order: on the PATH, else in the usual install folders (agentLocations()).
std::vector<AgentInfo> detectAgents();

// The program of agent `id` ("claude", "codex") outside the PATH, best first: the native installer (~/.local/bin),
// the npm global folder, then the copies bundled with the editor extensions (VS Code, Cursor, Windsurf) and the
// Claude desktop app, newest version first. Only existing files are returned. `home` is the user's home folder,
// `localAppData` and `appData` the Windows folders (empty elsewhere).
QStringList agentLocations(const QString& id, const QString& home, const QString& localAppData, const QString& appData);

// One thing an agent reported while it runs.
struct AgentEvent {
    enum class Kind { Text, Tool, Session, Done, Error };
    Kind kind = Kind::Text;
    QString text;  // the text, the tool name, the session id or the error
};

// Parsers of one line of the agents' JSON output (Claude Code stream-json, Codex exec --json). Hostile input:
// anything not understood is ignored.
std::vector<AgentEvent> parseClaudeLine(const QByteArray& line);
std::vector<AgentEvent> parseCodexLine(const QByteArray& line);

// The command line of one turn: arguments (the prompt goes to standard input).
struct AgentCall {
    QString program;
    QStringList arguments;
    QByteArray input;
};
AgentCall agentCall(const AgentInfo& agent, const QString& prompt, const QString& context, const QString& cliPath,
                    const QString& address, const QString& token, const QString& sessionId, const QString& mcpConfigFile);

// ---- the chat panel -----------------------------------------------------------------------------------------------

class AssistantPanel : public QWidget {
    Q_OBJECT

public:
    AssistantPanel(Session& session, Selection& selection, QWidget* parent = nullptr);
    ~AssistantPanel() override;

    // AI-01: off until the user turns it on (remembered).
    bool assistantOn() const;
    void setAssistantOn(bool on);  // without asking (tests)
    void refreshAgents();
    void setAgents(std::vector<AgentInfo> agents);  // tests
    void setCliPath(const QString& path) { m_cliPath = path; }
    QString cliPath() const;
    // Sends a message to the chosen agent; false when it cannot start.
    bool send(const QString& text);
    void stop();
    void newConversation();
    bool isRunning() const;
    QString transcript() const { return m_markdown; }
    AssistantBridge& bridge() { return *m_bridge; }
    // AI-12: agents started outside lvdHarness may connect (remembered; only while the assistant is on).
    bool externalAgentsAllowed() const;
    void setExternalAgentsAllowed(bool on);
    // Registers `lvdharness-cli mcp --connect auto` in Claude Code for this user (`claude mcp add --scope user`),
    // so Claude Code started anywhere finds lvdHarness by itself; runs in the background, the result in the status.
    bool registerWithClaudeCode();

signals:
    void message(const QString& text);
    void turnFinished();

private:
    void askToEnable();
    void sendTyped();
    void readOutput();
    void finished(int exitCode, QProcess::ExitStatus status);
    void handle(const AgentEvent& e);
    void render();
    void updateState();
    QString context() const;
    QString mcpConfigFile();

    Session& m_session;
    Selection& m_selection;
    std::unique_ptr<AssistantBridge> m_bridge;
    std::vector<AgentInfo> m_agents;
    QString m_cliPath;
    QString m_sessionAgent, m_sessionId;  // conversation to continue
    QString m_configFile;
    QPointer<QProcess> m_process;
    QByteArray m_stdout;
    QByteArray m_stderr;
    QString m_markdown;   // the conversation so far
    QString m_turnText;   // the agent's text of the running turn
    bool m_turnFailed = false;

    QStackedWidget* m_pages = nullptr;
    QComboBox* m_agentBox = nullptr;
    QTextBrowser* m_view = nullptr;
    QPlainTextEdit* m_input = nullptr;
    QPushButton* m_send = nullptr;
    QPushButton* m_stop = nullptr;
    QPushButton* m_new = nullptr;
    QCheckBox* m_external = nullptr;
    QPushButton* m_register = nullptr;
    QPointer<QProcess> m_registerProcess;
    QLabel* m_status = nullptr;
};

}  // namespace lvd::app
