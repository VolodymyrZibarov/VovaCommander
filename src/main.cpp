#include "CommanderWindow.h"

#include <QApplication>
#include <QIcon>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("VovaCommander"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));
    app.setWindowIcon(QIcon(QStringLiteral(":/vovacommander.ico")));

    CommanderWindow window;
    window.focusActivePanel();
    window.show();
    return app.exec();
}
