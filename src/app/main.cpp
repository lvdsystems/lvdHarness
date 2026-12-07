// SPDX-License-Identifier: Apache-2.0
#include <QApplication>
#include <QDir>
#include <QFileInfo>
#include <QLibraryInfo>
#include <QLocale>
#include <QSettings>
#include <QTimer>
#include <QTranslator>

#include "app/main_window.h"
#include "infra/log.h"
#include "lvd/version.h"

int main(int argc, char** argv) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("LVD Systems");
    QApplication::setApplicationName("lvdHarness");
    QApplication::setApplicationVersion(LVD_VERSION_FULL);
    // Portable mode: with "portable.txt" next to the executable, settings and the log live in <exe>/settings
    // instead of the registry, so the folder can run from a USB stick and be deleted without leftovers.
    lvd::infra::LogConfig log;
    const QDir exeDir(QApplication::applicationDirPath());
    if (QFileInfo::exists(exeDir.filePath("portable.txt"))) {
        const QString settings = exeDir.filePath("settings");
        QDir().mkpath(settings);
        QSettings::setDefaultFormat(QSettings::IniFormat);
        QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, settings);
        log.file = std::filesystem::path(QDir(settings).filePath("lvdharness.log").toStdWString());
    }
    lvd::infra::initLogging(log);
    LVD_LOG_INFO("app", "lvdHarness {} started{}", LVD_VERSION_FULL, log.file.empty() ? "" : " (portable)");

    // UI-04: the language chosen in View > Language, otherwise the system language. English is built in.
    const QString lang = QSettings().value("ui/language", "system").toString();
    const QLocale locale = lang == "system" ? QLocale::system() : QLocale(lang);
    QTranslator appTr, qtTr;
    if (locale.language() != QLocale::English) {
        if (appTr.load(locale, "lvdharness", "_", ":/i18n")) QApplication::installTranslator(&appTr);
        if (qtTr.load(locale, "qtbase", "_", QLibraryInfo::path(QLibraryInfo::TranslationsPath)))
            QApplication::installTranslator(&qtTr);  // standard dialogs and buttons
    }

    lvd::app::MainWindow window;
    window.show();
    // Options for the installer smoke test: --grab-window <file.png> saves the window, --quit-after-start exits
    // once the event loop has started. Any other argument is a file to open.
    QStringList args = QApplication::arguments();
    args.removeFirst();
    QString grab;
    bool quit = false;
    QString file;
    for (int i = 0; i < args.size(); ++i) {
        if (args[i] == "--quit-after-start") quit = true;
        else if (args[i] == "--grab-window" && i + 1 < args.size()) grab = args[++i];
        else file = args[i];
    }
    if (!file.isEmpty()) window.openFile(file, !quit);
    if (quit)
        QTimer::singleShot(800, &app, [&window, grab] {
            if (!grab.isEmpty()) window.grab().save(grab);
            QApplication::quit();
        });
    const int rc = QApplication::exec();
    lvd::infra::shutdownLogging();
    return rc;
}
