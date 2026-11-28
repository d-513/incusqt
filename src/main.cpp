#include "core/AdminBridge.h"
#include "core/IncusClient.h"
#include "ui/ConfigEditor.h"
#include "ui/MainWindow.h"
#include "ui/Pages.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QIcon>
#include <QTimer>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    app.setApplicationName("IncusQt");
    app.setApplicationVersion(INCUSQT_VERSION);
    app.setDesktopFileName("incusqt");
    app.setWindowIcon(QIcon::fromTheme("incusqt"));

    QCommandLineParser args;
    args.setApplicationDescription("A native desktop client for Incus");
    args.addHelpOption();
    args.addVersionOption();
    args.addOption({"page", "Open this section on start (instances, profiles, images, networks, ...).", "name"});
    args.addOption({"instance", "Open this instance on start.", "name"});
    args.addOption({"tab", "With --instance: overview, configuration, devices, snapshots, backups, files, terminal, console, logs.", "name"});
    // Development aid: render the window to an image and exit.
    QCommandLineOption shot(QStringList{"screenshot"}, "Save a screenshot of the window to <file> after <delay> ms and exit.", "file");
    QCommandLineOption delay(QStringList{"delay"}, "Delay for --screenshot in milliseconds.", "ms", "1500");
    QCommandLineOption devDialog(QStringList{"dev-dialog"}, "Development: open a dialog (create, images) before --screenshot.", "name");
    devDialog.setFlags(QCommandLineOption::HiddenFromHelp);
    args.addOption(devDialog);
    QCommandLineOption devAction(QStringList{"dev-action"}, "Development: run <start|stop|restart|freeze|unfreeze|delete>:<instance>.", "spec");
    devAction.setFlags(QCommandLineOption::HiddenFromHelp);
    args.addOption(devAction);
    QCommandLineOption devConfig(QStringList{"dev-config"}, "Development: ';'-separated ConfigEditor steps for the open instance.", "steps");
    devConfig.setFlags(QCommandLineOption::HiddenFromHelp);
    args.addOption(devConfig);
    QCommandLineOption devUnlock(QStringList{"dev-unlock"}, "Development: request administrator access on start.");
    devUnlock.setFlags(QCommandLineOption::HiddenFromHelp);
    args.addOption(devUnlock);
    args.addOption(shot);
    args.addOption(delay);
    args.process(app);

    Theme::apply(app);
    MainWindow window;
    if (args.isSet("page"))
        window.showPage(args.value("page"));
    if (args.isSet("instance"))
        window.openInstance(args.value("instance"), args.value("tab"));
    window.show();

    if (args.isSet(devDialog)) {
        QTimer::singleShot(900, &window, [&] {
            if (args.value(devDialog).startsWith("profile:"))
                showProfileEditor(&window, args.value(devDialog).mid(8));
            else if (args.value(devDialog) == "images")
                showRemoteImages(&window, [](const QJsonObject &) {}, "Select");
            else
                showCreateInstance(&window);
        });
    }
    if (args.isSet(devConfig)) {
        QTimer::singleShot(1800, &window, [&] {
            if (auto *editor = window.findChild<ConfigEditor *>())
                for (const QString &step : args.value(devConfig).split(';', Qt::SkipEmptyParts))
                    editor->automate(step);
        });
    }
    if (args.isSet(devUnlock))
        QTimer::singleShot(900, &window, [] { AdminBridge::instance()->unlock(); });
    if (args.isSet(devAction)) {
        QTimer::singleShot(900, &window, [&] {
            const QString action = args.value(devAction).section(':', 0, 0), name = args.value(devAction).section(':', 1);
            if (action == "delete")
                Pages::deleteInstance(name, true);
            else
                Pages::instanceAction(name, action);
        });
    }
    if (args.isSet(shot)) {
        QTimer::singleShot(args.value(delay).toInt(), &window, [&] {
            QWidget *target = &window;
            for (QWidget *w : QApplication::topLevelWidgets())
                if (w != &window && w->isVisible() && w->inherits("QDialog"))
                    target = w;
            target->grab().save(args.value(shot));
            app.quit();
        });
    }
    return app.exec();
}
