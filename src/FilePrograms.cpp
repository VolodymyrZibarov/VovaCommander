#include "FilePrograms.h"
#include "UserSettings.h"

#include <QDesktopServices>
#include <QCheckBox>
#include <QComboBox>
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
#include <QStandardPaths>
#include <QUrl>
#ifdef Q_OS_WIN
#include <qt_windows.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <QScopeGuard>
#endif

namespace {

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

    const auto *editor = addProgram(QStringLiteral("Editor (F4)"), QStringLiteral("programs/editor"),
#ifdef Q_OS_WIN
                                    QStringLiteral("Notepad++ or default text application"));
#elif defined(Q_OS_LINUX)
                                    QStringLiteral("Detect the editor automatically"));
#else
                                    QStringLiteral("Default text application"));
#endif
    const auto *terminal = addProgram(QStringLiteral("Terminal (F9)"), QStringLiteral("programs/terminal"),
                                      QStringLiteral("Detect the terminal automatically"));
    auto *readWarnings = new QCheckBox(QStringLiteral("Show folder read warnings"), &dialog);
    readWarnings->setChecked(settings.value(QStringLiteral("navigation/showFolderReadWarnings"), true).toBool());
    auto *skipUnwantedSystemFiles = new QCheckBox(QStringLiteral("Skip unwanted system files"), &dialog);
    skipUnwantedSystemFiles->setToolTip(
        QStringLiteral("Filter some system files"));
    skipUnwantedSystemFiles->setChecked(settings.value(skipUnwantedSystemFilesKey, true).toBool());
    skipUnwantedSystemFiles->hide();
    auto *links = new QComboBox(&dialog);
    links->addItem(QStringLiteral("Ask each time"), QStringLiteral("ask"));
    links->addItem(QStringLiteral("Include target sizes"), QStringLiteral("include"));
    links->addItem(QStringLiteral("Exclude target sizes"), QStringLiteral("exclude"));
    const int policy = links->findData(settings.value(folderSizeLinksKey));
    links->setCurrentIndex(policy < 0 ? 0 : policy);
    form->addRow(QStringLiteral("External links in folder sizes (Space)"), links);
    form->addRow(readWarnings);
    form->addRow(skipUnwantedSystemFiles);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    dialog.resize(560, dialog.sizeHint().height());
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;

    settings.remove(QStringLiteral("programs/viewer"));
    settings.setValue(QStringLiteral("programs/editor"), QDir::fromNativeSeparators(editor->text().trimmed()));
    settings.setValue(QStringLiteral("programs/terminal"), QDir::fromNativeSeparators(terminal->text().trimmed()));
    settings.setValue(QStringLiteral("navigation/showFolderReadWarnings"), readWarnings->isChecked());
    settings.setValue(skipUnwantedSystemFilesKey, skipUnwantedSystemFiles->isChecked());
    settings.setValue(folderSizeLinksKey, links->currentData());
    settings.sync();
    if (settings.status() != QSettings::NoError)
        QMessageBox::warning(parent, QStringLiteral("Options"), QStringLiteral("Could not save settings."));
}

QString FilePrograms::automaticEditor()
{
#ifdef Q_OS_WIN
    for (const char *variable : {"ProgramFiles", "ProgramFiles(x86)"}) {
        const QString root = qEnvironmentVariable(variable);
        if (!QDir::isAbsolutePath(root))
            continue;
        const QFileInfo candidate(QDir(root), QStringLiteral("Notepad++/notepad++.exe"));
        if (candidate.isFile() && candidate.isExecutable())
            return candidate.absoluteFilePath();
    }
    return QStandardPaths::findExecutable(QStringLiteral("notepad++.exe"));
#elif defined(Q_OS_LINUX)
    return QStandardPaths::findExecutable(QStringLiteral("subl"));
#else
    return {};
#endif
}

bool FilePrograms::openEditor(const QFileInfo &file)
{
    const QString configured = configuredEditor();
    const QString program = configured.isEmpty() ? automaticEditor() : configured;
    const QString path = file.absoluteFilePath();
    if (!program.isEmpty()) {
        const bool started = QProcess::startDetached(program, {QDir::toNativeSeparators(path)},
                                                     QDir::toNativeSeparators(file.absolutePath()));
#ifdef Q_OS_WIN
        if (!started && configured.isEmpty())
            return openWithDefaultTextApp(path);
#endif
        return started;
    }
    return openWithDefaultTextApp(path);
}

bool FilePrograms::openAssociatedFile(const QString &path)
{
#ifdef Q_OS_WIN
    return launchWithShell(path);
#else
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

QString FilePrograms::configuredEditor()
{
    return userSettings().value(QStringLiteral("programs/editor")).toString();
}

QString FilePrograms::terminalProgram()
{
    return userSettings().value(QStringLiteral("programs/terminal")).toString();
}
