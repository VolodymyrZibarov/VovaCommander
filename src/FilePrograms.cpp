#include "FilePrograms.h"

#include <QDesktopServices>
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
#endif

namespace {

QSettings fileProgramSettings()
{
    return QSettings(QStringLiteral("VovaCommander"), QStringLiteral("VovaCommander"));
}

QString settingsKey(FilePrograms::Mode mode)
{
    return mode == FilePrograms::Mode::View ? QStringLiteral("programs/viewer")
                                          : QStringLiteral("programs/editor");
}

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

    const QString nativePath = QDir::toNativeSeparators(path);
    SHELLEXECUTEINFOW launch{};
    launch.cbSize = sizeof(launch);
    launch.fMask = SEE_MASK_CLASSNAME | SEE_MASK_FLAG_NO_UI;
    launch.lpVerb = L"open";
    launch.lpFile = reinterpret_cast<const wchar_t *>(nativePath.utf16());
    launch.lpClass = reinterpret_cast<const wchar_t *>(programId.utf16());
    launch.nShow = SW_SHOWNORMAL;
    return ShellExecuteExW(&launch);
#else
    return QDesktopServices::openUrl(QUrl::fromLocalFile(path));
#endif
}

}

void FilePrograms::configure(QWidget *parent)
{
    QSettings settings = fileProgramSettings();
    QDialog dialog(parent);
    dialog.setWindowTitle(QObject::tr("Options"));
    auto *form = new QFormLayout(&dialog);

    auto addProgram = [&dialog, form, &settings](const QString &label, Mode mode) {
        auto *edit = new QLineEdit(QDir::toNativeSeparators(settings.value(settingsKey(mode)).toString()), &dialog);
        edit->setPlaceholderText(QObject::tr("Default text application"));
        auto *browse = new QPushButton(QObject::tr("Browse…"), &dialog);
        auto *row = new QHBoxLayout;
        row->addWidget(edit, 1);
        row->addWidget(browse);
        form->addRow(label, row);
        edit->setAccessibleName(label);
        QObject::connect(browse, &QPushButton::clicked, &dialog, [&dialog, edit] {
            const QString program = QFileDialog::getOpenFileName(&dialog, QObject::tr("Choose a program"),
                                                                edit->text());
            if (!program.isEmpty())
                edit->setText(QDir::toNativeSeparators(program));
        });
        return edit;
    };

    const auto *viewer = addProgram(QObject::tr("Viewer (F3)"), Mode::View);
    const auto *editor = addProgram(QObject::tr("Editor (F4)"), Mode::Edit);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    form->addRow(buttons);
    dialog.resize(560, dialog.sizeHint().height());
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    if (dialog.exec() != QDialog::Accepted)
        return;

    settings.setValue(settingsKey(Mode::View), QDir::fromNativeSeparators(viewer->text().trimmed()));
    settings.setValue(settingsKey(Mode::Edit), QDir::fromNativeSeparators(editor->text().trimmed()));
    settings.sync();
    if (settings.status() != QSettings::NoError)
        QMessageBox::warning(parent, QObject::tr("Options"), QObject::tr("Could not save the file programs."));
}

bool FilePrograms::open(const QFileInfo &file, Mode mode)
{
    const QSettings settings = fileProgramSettings();
    const QString program = settings.value(settingsKey(mode)).toString();
    const QString path = file.absoluteFilePath();
    if (program.isEmpty())
        return openWithDefaultTextApp(path);

    return QProcess::startDetached(program, {QDir::toNativeSeparators(path)},
                                   QDir::toNativeSeparators(file.absolutePath()));
}
