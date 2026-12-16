#include "FileConflicts.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QLabel>
#include <QMutex>
#include <QPushButton>
#include <QVBoxLayout>
#include <QWaitCondition>

#include <filesystem>
#include <memory>

namespace {

struct ConflictAnswer
{
    QMutex mutex;
    QWaitCondition ready;
    bool abandoned = false;
    std::optional<FileConflictAction> action;
    bool applyToAll = false;
};

constexpr int allFlag = 16;

void showConflict(QWidget *owner, const QString &source, const QString &destination, bool batch,
                  const std::shared_ptr<ConflictAnswer> &answer)
{
    {
        const QMutexLocker lock(&answer->mutex);
        if (answer->abandoned)
            return;
        if (!owner) {
            answer->action = FileConflictAction::Abort;
            answer->ready.wakeOne();
            return;
        }
    }
    QWidget *modal = QApplication::activeModalWidget();
    auto *dialog = new QDialog(modal && modal->parentWidget() == owner ? modal : owner);
    dialog->setWindowTitle(QStringLiteral("Destination file already exists"));
    dialog->setWindowModality(Qt::WindowModal);
    auto *layout = new QVBoxLayout(dialog);
    const auto addPath = [layout, dialog](const QString &caption, const QString &path) {
        auto *label = new QLabel(caption + QDir::toNativeSeparators(path), dialog);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        layout->addWidget(label);
    };
    addPath(QStringLiteral("Incoming file: "), source);
    addPath(QStringLiteral("Destination file: "), destination);

    auto *buttons = new QGridLayout;
    layout->addLayout(buttons);
    const auto addButton = [dialog, buttons](const QString &text, FileConflictAction action,
                                            int row, int column, bool all = false) {
        auto *button = new QPushButton(text, dialog);
        buttons->addWidget(button, row, column);
        QObject::connect(button, &QPushButton::clicked, dialog, [dialog, action, all] {
            dialog->done(static_cast<int>(action) | (all ? allFlag : 0));
        });
        return button;
    };
    addButton(QStringLiteral("Overwrite"), FileConflictAction::Overwrite, 0, 0);
    auto *skip = addButton(QStringLiteral("Skip"), FileConflictAction::Skip, 0, 1);
    skip->setDefault(true);
    skip->setFocus();
    if (batch) {
        addButton(QStringLiteral("Overwrite all"), FileConflictAction::Overwrite, 1, 0, true);
        addButton(QStringLiteral("Skip all"), FileConflictAction::Skip, 1, 1, true);
    }
    addButton(batch ? QStringLiteral("Auto-rename incoming files") : QStringLiteral("Rename incoming file"),
              FileConflictAction::RenameIncoming, 2, 0, batch);
    addButton(batch ? QStringLiteral("Auto-rename destination files") : QStringLiteral("Rename destination file"),
              FileConflictAction::RenameExisting, 2, 1, batch);
    addButton(QStringLiteral("Abort"), FileConflictAction::Abort, 3, 1);

    QObject::connect(dialog, &QDialog::finished, dialog, [answer, dialog](int result) {
        const QMutexLocker lock(&answer->mutex);
        answer->action = result == QDialog::Rejected ? FileConflictAction::Abort
                                                     : static_cast<FileConflictAction>(result & ~allFlag);
        answer->applyToAll = (result & allFlag) != 0;
        answer->ready.wakeOne();
        dialog->deleteLater();
    });
    dialog->resize(560, dialog->sizeHint().height());
    dialog->show();
}

}

bool hasFileSystemEntry(const QString &path)
{
    const QFileInfo item(path);
    return item.exists() || item.isSymLink() || item.isJunction();
}

QString availableFileName(const QString &path)
{
    const QFileInfo item(path);
    const QString name = item.fileName();
    const qsizetype dot = name.lastIndexOf(u'.');
    const QString base = dot > 0 ? name.left(dot) : name;
    const QString extension = dot > 0 ? name.mid(dot) : QString();
    const QDir directory = item.absoluteDir();
    for (int sequence = 2;; ++sequence) {
        const QString candidate = directory.filePath(QStringLiteral("%1 (%2)%3").arg(base).arg(sequence).arg(extension));
        if (!hasFileSystemEntry(candidate))
            return candidate;
    }
}

FileConflicts::FileConflicts(QWidget *owner) : owner_(owner)
{
}

FileTarget FileConflicts::resolve(const QString &source, const QString &destination, bool batch,
                                  const CancellationCheck &canceled)
{
    if (aborted_ || canceled())
        return {destination, FileConflictAction::Abort, {}};
    const QFileInfo existing(destination);
    if (!existing.exists() && !existing.isSymLink() && !existing.isJunction())
        return {destination, FileConflictAction::KeepName, {}};
    if (existing.isDir() || existing.isJunction())
        return {destination, FileConflictAction::Skip, QStringLiteral("The destination name belongs to a folder.")};
    std::error_code error;
    if (std::filesystem::equivalent(QFileInfo(source).filesystemAbsoluteFilePath(),
                                    existing.filesystemAbsoluteFilePath(), error)) {
        return {destination, FileConflictAction::Skip, QStringLiteral("The source and destination are the same file.")};
    }

    FileConflictAction action;
    if (remembered_) {
        action = *remembered_;
    } else {
        auto answer = std::make_shared<ConflictAnswer>();
        QMetaObject::invokeMethod(qApp, [owner = owner_, source, destination, batch, answer] {
            showConflict(owner, source, destination, batch, answer);
        }, Qt::QueuedConnection);
        const QMutexLocker lock(&answer->mutex);
        while (!answer->action && !canceled())
            answer->ready.wait(&answer->mutex, 50);
        answer->abandoned = !answer->action;
        action = answer->action.value_or(FileConflictAction::Abort);
        if (answer->applyToAll)
            remembered_ = action;
    }
    if (action == FileConflictAction::Abort)
        aborted_ = true;
    const QString target = action == FileConflictAction::RenameIncoming ? availableFileName(destination) : destination;
    return {target, action, {}};
}
