#include "CommanderWindow.h"
#include "AppColors.h"
#include "LineEditSelection.h"

#include <QApplication>
#include <QIcon>
#include <QLocale>
#include <QPalette>

int main(int argc, char *argv[])
{
    QApplication app(argc, argv);
    LineEditSelection selection;
    app.installEventFilter(&selection);
    app.setApplicationName(QStringLiteral("VovaCommander"));
#ifdef Q_OS_LINUX
    app.setDesktopFileName(QStringLiteral("VovaCommander"));
#endif
    app.setApplicationVersion(QStringLiteral(VOVACOMMANDER_VERSION));
    QLocale::setDefault(QLocale(QLocale::English));
    app.setWindowIcon(QIcon(QStringLiteral(":/vovacommander.ico")));
    QPalette palette;
    palette.setColor(QPalette::Highlight, iconOrange);
    palette.setColor(QPalette::Accent, iconOrange);
    palette.setColor(QPalette::HighlightedText, Qt::white);
    app.setPalette(palette);
    // The native style darkens the accent for edit borders. Keep framed edits exact.
    app.setStyleSheet(QStringLiteral(
        "QLineEdit[frame=\"true\"]:focus { border: 1px solid %1; border-radius: 2px; }")
        .arg(iconOrange.name()));

    CommanderWindow window;
    window.focusActivePanel();
    window.show();
    return app.exec();
}
