// SPDX-License-Identifier: Apache-2.0
#include "app/help.h"

#include <QAbstractTextDocumentLayout>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QScrollBar>
#include <QSettings>
#include <QTextBlock>
#include <QTextBrowser>
#include <QVBoxLayout>

#include <algorithm>
#include <system_error>

#include "core/harness_io.h"
#include "infra/paths.h"
#include "lvd/version.h"

namespace lvd::app {

namespace fs = std::filesystem;

namespace {

// Folders next to the program first (installed), then the source tree (development: data/.. is the repository).
std::vector<fs::path> roots(const char* installed, const char* source) {
    std::vector<fs::path> out;
    if (const fs::path exe = infra::executableDir(); !exe.empty()) {
        out.push_back(exe / installed);
        out.push_back(exe / ".." / "share" / "lvdharness" / installed);
    }
    if (const fs::path data = infra::findDataDir("libraries"); !data.empty()) out.push_back(data.parent_path().parent_path() / source);
    return out;
}

QString slug(QString text) {
    text = text.toLower();
    text.remove(QRegularExpression("[^a-z0-9 \\-]"));
    text.replace(' ', '-');
    return text;
}

}  // namespace

fs::path manualFile() {
    std::error_code ec;
    for (const fs::path& r : roots("doc/manual", "docs/manual"))
        if (fs::is_regular_file(r / "user-manual.md", ec)) return (r / "user-manual.md").lexically_normal();
    return {};
}

std::vector<std::pair<QString, fs::path>> exampleProjects() {
    std::vector<std::pair<QString, fs::path>> out;
    std::error_code ec;
    for (const fs::path& r : roots("samples", "examples")) {
        if (!fs::is_directory(r, ec)) continue;
        for (const auto& dir : fs::directory_iterator(r, ec)) {
            if (!dir.is_directory(ec)) continue;
            for (const auto& f : fs::directory_iterator(dir.path(), ec))
                if (core::hasExtension(f.path(), core::kProjectExtension)) {
                    out.emplace_back(QString::fromStdWString(dir.path().filename().wstring()), f.path().lexically_normal());
                    break;
                }
        }
        if (!out.empty()) break;
    }
    std::sort(out.begin(), out.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    return out;
}

QStringList recentFiles() {
    return QSettings().value("recent/files").toStringList();
}

namespace {
// One spelling per file: the real path when it exists (no "..", no 8.3 names), and on Windows the same file
// in another case or with backslashes is the same entry.
QString recentKey(const QString& file) {
    const QFileInfo info(file);
    const QString canonical = info.canonicalFilePath();
    return canonical.isEmpty() ? info.absoluteFilePath() : canonical;
}
constexpr Qt::CaseSensitivity kPathCase =
#ifdef Q_OS_WIN
    Qt::CaseInsensitive;
#else
    Qt::CaseSensitive;
#endif
void removeFrom(QStringList& list, const QString& path) {
    list.removeIf([&](const QString& f) { return QString::compare(QFileInfo(f).absoluteFilePath(), path, kPathCase) == 0; });
}
}  // namespace

void addRecentFile(const QString& file) {
    QStringList list = recentFiles();
    const QString path = recentKey(file);
    removeFrom(list, path);
    list.prepend(path);
    while (list.size() > kMaxRecent) list.removeLast();
    QSettings().setValue("recent/files", list);
}

void removeRecentFile(const QString& file) {
    QStringList list = recentFiles();
    removeFrom(list, QFileInfo(file).absoluteFilePath());
    removeFrom(list, recentKey(file));
    QSettings().setValue("recent/files", list);
}

void clearRecentFiles() {
    QSettings().remove("recent/files");
}

// ---- manual ----------------------------------------------------------------------------------------------------

ManualDialog::ManualDialog(QWidget* parent) : QDialog(parent) {
    setWindowTitle(tr("lvdHarness User Manual"));
    auto* layout = new QVBoxLayout(this);
    auto* bar = new QHBoxLayout;
    m_find = new QLineEdit(this);
    m_find->setObjectName("manualFind");
    m_find->setPlaceholderText(tr("Find in the manual (Enter: next)"));
    m_find->setClearButtonEnabled(true);
    bar->addWidget(m_find, 1);
    layout->addLayout(bar);
    m_browser = new QTextBrowser(this);
    m_browser->setOpenLinks(false);  // NFR-04: nothing is fetched; links inside the manual are followed here
    layout->addWidget(m_browser, 1);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close, this);
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(buttons);

    const fs::path file = manualFile();
    if (file.empty()) {
        m_browser->setPlainText(tr("The user manual is not installed. It is docs/manual/user-manual.md in the source code."));
    } else {
        m_browser->setSearchPaths({QString::fromStdWString(file.parent_path().wstring())});
        m_browser->setSource(QUrl::fromLocalFile(QString::fromStdWString(file.wstring())), QTextDocument::MarkdownResource);
    }
    connect(m_find, &QLineEdit::returnPressed, this, [this] {
        const QString text = m_find->text();
        if (text.isEmpty()) return;
        if (!m_browser->find(text)) {  // from the top again
            m_browser->moveCursor(QTextCursor::Start);
            m_browser->find(text);
        }
    });
    connect(m_browser, &QTextBrowser::anchorClicked, this, [this](const QUrl& url) {
        if (!url.fragment().isEmpty() && (url.path().isEmpty() || url.path().endsWith("user-manual.md"))) {
            // "#6-part-library": the heading whose text gives that anchor
            const QString target = url.fragment();
            for (QTextBlock b = m_browser->document()->begin(); b.isValid(); b = b.next())
                if (b.blockFormat().headingLevel() > 0 && slug(b.text()) == target) {
                    showSection(b.text());
                    return;
                }
        }
    });
    resize(980, 760);
}

bool ManualDialog::showSection(const QString& text) {
    QTextDocument* doc = m_browser->document();
    for (QTextBlock b = doc->begin(); b.isValid(); b = b.next()) {
        if (b.blockFormat().headingLevel() == 0 || !b.text().contains(text, Qt::CaseInsensitive)) continue;
        QTextCursor c(b);
        m_browser->setTextCursor(c);
        m_browser->verticalScrollBar()->setValue(static_cast<int>(doc->documentLayout()->blockBoundingRect(b).top()));
        return true;
    }
    return false;
}

// ---- welcome page ----------------------------------------------------------------------------------------------

WelcomePage::WelcomePage(QWidget* parent) : QWidget(parent) {
    setObjectName("welcomePage");
    auto* outer = new QHBoxLayout(this);
    auto* column = new QVBoxLayout;
    outer->addStretch(1);
    outer->addLayout(column, 3);
    outer->addStretch(1);
    column->addStretch(1);
    auto* title = new QLabel(QStringLiteral("lvdHarness"), this);
    QFont f = title->font();
    f.setPointSizeF(f.pointSizeF() * 2.2);
    f.setBold(true);
    title->setFont(f);
    column->addWidget(title);
    auto* subtitle = new QLabel(tr("Version %1 - cable harness design from the netlist to the build documents").arg(LVD_VERSION_FULL), this);
    subtitle->setWordWrap(true);
    column->addWidget(subtitle);
    column->addSpacing(16);

    auto* buttons = new QHBoxLayout;
    auto* newButton = new QPushButton(tr("New Project..."), this);
    auto* openButton = new QPushButton(tr("Open..."), this);
    auto* manualButton = new QPushButton(tr("User Manual"), this);
    newButton->setObjectName("welcomeNew");
    openButton->setObjectName("welcomeOpen");
    manualButton->setObjectName("welcomeManual");
    for (QPushButton* b : {newButton, openButton, manualButton}) {
        b->setMinimumHeight(34);
        buttons->addWidget(b);
    }
    buttons->addStretch(1);
    column->addLayout(buttons);
    column->addSpacing(16);

    auto* lists = new QHBoxLayout;
    auto addList = [&](const QString& heading, const char* name) {
        auto* box = new QVBoxLayout;
        auto* label = new QLabel(QStringLiteral("<b>%1</b>").arg(heading.toHtmlEscaped()), this);
        auto* list = new QListWidget(this);
        list->setObjectName(name);
        list->setMinimumHeight(180);
        box->addWidget(label);
        box->addWidget(list, 1);
        lists->addLayout(box, 1);
        return list;
    };
    m_recent = addList(tr("Recent Files"), "welcomeRecent");
    m_examples = addList(tr("Examples"), "welcomeExamples");
    column->addLayout(lists, 2);
    auto* hint = new QLabel(tr("Tip: Ctrl+Shift+P finds any command by name; Ctrl+1 to Ctrl+7 switch the stages; "
                               "W turns the wire tool on in the netlist."),
                            this);
    hint->setWordWrap(true);
    column->addWidget(hint);
    column->addStretch(2);

    connect(newButton, &QPushButton::clicked, this, &WelcomePage::newProjectRequested);
    connect(openButton, &QPushButton::clicked, this, &WelcomePage::openRequested);
    connect(manualButton, &QPushButton::clicked, this, &WelcomePage::manualRequested);
    for (QListWidget* list : {m_recent, m_examples})
        connect(list, &QListWidget::itemActivated, this, [this](QListWidgetItem* it) {
            const QString file = it->data(Qt::UserRole).toString();
            if (!file.isEmpty()) emit openFileRequested(file);
        });
    for (const auto& [name, file] : exampleProjects()) {
        auto* it = new QListWidgetItem(name, m_examples);
        it->setData(Qt::UserRole, QString::fromStdWString(file.wstring()));
        it->setToolTip(QString::fromStdWString(file.wstring()));
    }
    if (m_examples->count() == 0) new QListWidgetItem(tr("(no examples installed)"), m_examples);
    refresh();
}

void WelcomePage::refresh() {
    m_recent->clear();
    for (const QString& file : recentFiles()) {
        const QFileInfo info(file);
        if (!info.exists()) continue;  // moved or deleted since
        auto* it = new QListWidgetItem(QStringLiteral("%1   (%2)").arg(info.fileName(), QDir::toNativeSeparators(info.absolutePath())), m_recent);
        it->setData(Qt::UserRole, file);
        it->setToolTip(file);
    }
    if (m_recent->count() == 0) new QListWidgetItem(tr("(none yet)"), m_recent);
}

}  // namespace lvd::app
