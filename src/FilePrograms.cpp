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

QString defaultProgram(FilePrograms::Mode mode)
{
#ifdef Q_OS_WIN
    if (mode == FilePrograms::Mode::Edit) {
        const QDir windows(qEnvironmentVariable("SystemRoot", QStringLiteral("C:/Windows")));
        return windows.filePath(QStringLiteral("System32/notepad.exe"));
    }
#else
    Q_UNUSED(mode);
#endif
    return {};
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
        const QString defaultPath = defaultProgram(mode);
        edit->setPlaceholderText(defaultPath.isEmpty() ? QObject::tr("Default application")
                                                        : QDir::toNativeSeparators(defaultPath));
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
    QString program = settings.value(settingsKey(mode)).toString();
    if (program.isEmpty())
        program = defaultProgram(mode);

    const QString path = file.absoluteFilePath();
    if (program.isEmpty())
        return QDesktopServices::openUrl(QUrl::fromLocalFile(path));

    return QProcess::startDetached(program, {QDir::toNativeSeparators(path)},
                                   QDir::toNativeSeparators(file.absolutePath()));
}
