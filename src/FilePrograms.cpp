#include "FilePrograms.h"
#include "UserSettings.h"

#include <QDesktopServices>
#include <QCheckBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QHBoxLayout>
#include <QLineEdit>
#include <QMessageBox>
#include <QProcess>
#include <QPushButton>
#include <QSettings>
#include <QUrl>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <QScopeGuard>
#endif

namespace {

QString settingsKey(FilePrograms::Mode mode)
{
    return mode == FilePrograms::Mode::View ? QStringLiteral("programs/viewer")
                                          : QStringLiteral("programs/editor");
}

#ifdef Q_OS_WIN
bool launchWithShell(const QString &path, const wchar_t *programId = nullptr)
{
    const HRESULT com = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED | COINIT_DISABLE_OLE1DDE);
    const auto release = qScopeGuard([com] { if (SUCCEEDED(com)) CoUninitialize(); });
    const QString nativePath = QDir::toNativeSeparators(path);
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_FLAG_NO_UI | SEE_MASK_NOASYNC;
    if (programId)
        launch.fMask |= SEE_MASK_CLASSNAME;
    launch.lpVerb = L"open";
    launch.lpFile = reinterpret_cast<const wchar_t *>(nativePath.utf16());
    launch.lpClass = programId;
    launch.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&launch);
}
#endif

bool openWithDefaultTextApp(const QString &path)
{
#ifdef Q_OS_WIN
    DWORD length = 0;
    if (AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_PROGID, L".txt", nullptr, nullptr, &length) != S_FALSE
        || length == 0)
        return false;
    QString programId(length, Qt::Uninitialized);
    if (FAILED(AssocQueryStringW(ASSOCF_INIT_IGNOREUNKNOWN, ASSOCSTR_PROGID, L".txt", nullptr,
                                 reinterpret_cast<wchar_t *>(programId.data()), &length)))
        return false;

    return launchWithShell(path, reinterpret_cast<const wchar_t *>(programId.utf16()));
#else
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

}

void FilePrograms::configure(QWidget *parent)
{
    QSettings settings = userSettings();
    QDialog dialog(parent);
    dialog.setWindowTitle(QStringLiteral("Settings"));
    auto *form = new QFormLayout(&dialog);

    auto addProgram = [&dialog, form, &settings](const QString &label, const QString &key, const QString &placeholder) {
        auto *edit = new QLineEdit(QDir::toNativeSeparators(settings.value(key).toString()), &dialog);
        edit->setPlaceholderText(placeholder);
        auto *browse = new QPushButton(QStringLiteral("Browse…"), &dialog);
        auto *row = new QHBoxLayout;
        row->addWidget(edit, 1);
        row->addWidget(browse);
        form->addRow(label, row);
        edit->setAccessibleName(label);
        QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, edit] {
            const QString program = QFileDialog::getOpenFileName(&dialog, QStringLiteral("Choose a program"),
                                                                edit->text());
            if (!program.isEmpty())
                edit->setText(QDir::toNativeSeparators(program));
        });
        return edit;
    };

    const auto *viewer = addProgram(QStringLiteral("Viewer (F3)"), settingsKey(Mode::View), QStringLiteral("Default text application"));
    const auto *editor = addProgram(QStringLiteral("Editor (F4)"), settingsKey(Mode::Edit), QStringLiteral("Default text application"));
    const auto *terminal = addProgram(QStringLiteral("Terminal (F9)"), QStringLiteral("programs/terminal"),
                                      QStringLiteral("Detect the terminal automatically"));
    auto *readWarnings = new QCheckBox(QStringLiteral("Show folder read warnings"), &dialog);
    readWarnings->setChecked(settings.value(QStringLiteral("navigation/showFolderReadWarnings"), true).toBool());
    form->addRow(readWarnings);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    dialog.resize(560, dialog.sizeHint().height());
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;

    settings.setValue(settingsKey(Mode::View), QDir::fromNativeSeparators(viewer->text().trimmed()));
    settings.setValue(settingsKey(Mode::Edit), QDir::fromNativeSeparators(editor->text().trimmed()));
    settings.setValue(QStringLiteral("programs/terminal"), QDir::fromNativeSeparators(terminal->text().trimmed()));
    settings.setValue(QStringLiteral("navigation/showFolderReadWarnings"), readWarnings->isChecked());
    settings.sync();
    if (settings.status() != QSettings::NoError)
        QMessageBox::warning(parent, QStringLiteral("Options"), QStringLiteral("Could not save the file programs."));
}

bool FilePrograms::open(const QFileInfo &file, Mode mode)
{
    const QSettings settings = userSettings();
    const QString program = settings.value(settingsKey(mode)).toString();
    const QString path = file.absoluteFilePath();
    if (program.isEmpty())
        return openWithDefaultTextApp(path);

    return QProcess::startDetached(program, {QDir::toNativeSeparators(path)},
                                   QDir::toNativeSeparators(file.absolutePath()));
}

bool FilePrograms::openAssociatedFile(const QString &path)
{
#ifdef Q_OS_WIN
    return launchWithShell(path);
#else
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

QString FilePrograms::configuredProgram(Mode mode)
{
    return userSettings().value(settingsKey(mode)).toString();
}

QString FilePrograms::terminalProgram()
{
    return userSettings().value(QStringLiteral("programs/terminal")).toString();
}
