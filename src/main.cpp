#include "CommanderWindow.h"

#include <QApplication>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("VovaCommander"));
    app.setApplicationVersion(QStringLiteral("0.1.0"));

    CommanderWindow window;
    window.focusActivePanel();
    window.show();
    return app.exec();
}
