#include "CommanderWindow.h"

#include <QApplication>
#include <QIcon>
#include <QLocale>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("VovaCommander"));
#ifdef Q_OS_LINUX
    app.setDesktopFileName(QStringLiteral("VovaCommander"));
#endif
    app.setApplicationVersion(QStringLiteral(VOVACOMMANDER_VERSION));
    QLocale::setDefault(QLocale(QLocale::English));
    app.setWindowIcon(QIcon(QStringLiteral(":/vovacommander.ico")));

    CommanderWindow window;
    window.focusActivePanel();
    window.show();
    return app.exec();
}
