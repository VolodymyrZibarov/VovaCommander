#include "FileConflicts.h"

#include <QApplication>
#include <QDialog>
#include <QDir>
#include <QFileInfo>
#include <QGridLayout>
#include <QHash>
#include <QKeyEvent>
#include <QKeySequence>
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

class ConflictDialog final : public QDialog
{
public:
    explicit ConflictDialog(QWidget *parent) : QDialog(parent), buttons_(new QGridLayout)
    {
        auto *layout = new QVBoxLayout(this);
        layout->addLayout(buttons_);
    }

    void addPath(const QString &caption, const QString &path)
    {
        auto *label = new QLabel(caption + QDir::toNativeSeparators(path), this);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setTextInteractionFlags(Qt::TextSelectableByMouse);
        static_cast<QVBoxLayout *>(layout())->insertWidget(layout()->count() - 1, label);
    }

    QPushButton *addChoice(const QString &text, Qt::Key key, FileConflictAction action,
                           int row, int column, bool all = false)
    {
        const QString mnemonic = QKeySequence(key).toString();
        auto *button = new QPushButton(QStringLiteral("%1 (&%2)").arg(text, mnemonic), this);
        buttons_->addWidget(button, row, column);
        button->installEventFilter(this);
        shortcuts_.insert(key, button);
        connect(button, &QPushButton::clicked, this, [this, action, all] {
            done(static_cast<int>(action) | (all ? allFlag : 0));
        });
        return button;
    }

protected:
    void keyPressEvent(QKeyEvent *key) override
    {
        if (!(key->modifiers() & ~(Qt::ShiftModifier | Qt::KeypadModifier))) {
            if (auto *button = shortcuts_.value(key->key())) {
                key->accept();
                button->click();
                return;
            }
        }
        QDialog::keyPressEvent(key);
    }

    bool eventFilter(QObject *object, QEvent *event) override
    {
        if (event->type() != QEvent::KeyPress)
            return QDialog::eventFilter(object, event);

        const auto *key = static_cast<QKeyEvent *>(event);
        const int dx = (key->key() == Qt::Key_Right) - (key->key() == Qt::Key_Left);
        const int dy = (key->key() == Qt::Key_Down) - (key->key() == Qt::Key_Up);
        if ((!dx && !dy) || (key->modifiers() & ~Qt::KeypadModifier))
            return QDialog::eventFilter(object, event);

        int row, column, rowSpan, columnSpan;
        const int index = buttons_->indexOf(static_cast<QWidget *>(object));
        buttons_->getItemPosition(index, &row, &column, &rowSpan, &columnSpan);
        auto *next = buttons_->itemAtPosition(row + dy, column + dx);
        if (next && next->widget()->isEnabled())
            next->widget()->setFocus(Qt::OtherFocusReason);
        return true;
    }

private:
    QGridLayout *buttons_;
    QHash<int, QPushButton *> shortcuts_;
};

using ConfigureDialog = std::function<QPushButton *(ConflictDialog *)>;

void showQuestion(QWidget *owner, const ConfigureDialog &configure,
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
    auto *dialog = new ConflictDialog(modal && modal->parentWidget() == owner ? modal : owner);
    dialog->setWindowModality(Qt::WindowModal);
    auto *defaultButton = configure(dialog);
    defaultButton->setDefault(true);
    defaultButton->setFocus();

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

FileConflictAction ask(QPointer<QWidget> owner, const CancellationCheck &canceled,
                       const ConfigureDialog &configure, bool *applyToAll = nullptr)
{
    auto answer = std::make_shared<ConflictAnswer>();
    QMetaObject::invokeMethod(qApp, [owner, configure, answer] {
        showQuestion(owner, configure, answer);
    }, Qt::QueuedConnection);
    const QMutexLocker lock(&answer->mutex);
    while (!answer->action && !canceled())
        answer->ready.wait(&answer->mutex, 50);
    answer->abandoned = !answer->action;
    if (applyToAll)
        *applyToAll = answer->applyToAll;
    return answer->action.value_or(FileConflictAction::Abort);
}

QPushButton *configureConflict(ConflictDialog *dialog, const QString &source, const QString &destination, bool batch)
{
    dialog->setWindowTitle(QStringLiteral("Destination file already exists"));
    dialog->addPath(QStringLiteral("Incoming file: "), source);
    dialog->addPath(QStringLiteral("Destination file: "), destination);
    auto *defaultButton = dialog->addChoice(QStringLiteral("Overwrite"), Qt::Key_Y, FileConflictAction::Overwrite, 0, 0);
    dialog->addChoice(QStringLiteral("Skip"), Qt::Key_N, FileConflictAction::Skip, 0, 1);
    if (batch) {
        defaultButton = dialog->addChoice(QStringLiteral("Overwrite all"), Qt::Key_L, FileConflictAction::Overwrite, 1, 0, true);
        dialog->addChoice(QStringLiteral("Skip all"), Qt::Key_E, FileConflictAction::Skip, 1, 1, true);
    }
    const int renameRow = batch ? 2 : 1;
    dialog->addChoice(batch ? QStringLiteral("Auto-rename incoming files") : QStringLiteral("Rename incoming file"),
                      Qt::Key_R, FileConflictAction::RenameIncoming, renameRow, 0, batch);
    dialog->addChoice(batch ? QStringLiteral("Auto-rename destination files") : QStringLiteral("Rename destination file"),
                      Qt::Key_D, FileConflictAction::RenameExisting, renameRow, 1, batch);
    dialog->addChoice(QStringLiteral("Abort"), Qt::Key_A, FileConflictAction::Abort, renameRow + 1, 1);
    return defaultButton;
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

FileConflicts::FileConflicts(QWidget *owner, const QString &failureTitle)
    : owner_(owner), failureTitle_(failureTitle)
{
}

void FileConflicts::fail(const QString &path, const QString &reason, const CancellationCheck &canceled)
{
    if (aborted_ || canceled())
        return;
    QString label = reason.trimmed();
    if (label.endsWith(u'.'))
        label.chop(1);
    failures_.append(QStringLiteral("%1: %2").arg(label, QDir::toNativeSeparators(path)));
    if (skipErrors_)
        return;
    const auto action = ask(owner_, canceled, [title = failureTitle_, path, reason](ConflictDialog *dialog) {
        dialog->setWindowTitle(title);
        dialog->addPath({}, path);
        dialog->addPath({}, reason);
        auto *skip = dialog->addChoice(QStringLiteral("Skip"), Qt::Key_S, FileConflictAction::Skip, 0, 0);
        dialog->addChoice(QStringLiteral("Skip all"), Qt::Key_L, FileConflictAction::Skip, 0, 1, true);
        dialog->addChoice(QStringLiteral("Abort"), Qt::Key_A, FileConflictAction::Abort, 0, 2);
        return skip;
    }, &skipErrors_);
    aborted_ = action == FileConflictAction::Abort;
}

bool FileConflicts::moveReadOnly(const QString &path, bool destination, const CancellationCheck &canceled)
{
    if (aborted_ || canceled())
        return false;
    if (moveReadOnly_.has_value())
        return *moveReadOnly_;
    bool all = false;
    const auto action = ask(owner_, canceled, [path, destination](ConflictDialog *dialog) {
        dialog->setWindowTitle(QStringLiteral("Move read-only file"));
        dialog->addPath(destination ? QStringLiteral("The destination file is read-only: ")
                                    : QStringLiteral("The source file is read-only: "), path);
        dialog->addPath(destination ? QStringLiteral("Allow the move to replace this file?")
                                    : QStringLiteral("Allow the move and keep the file read-only at its destination?"), {});
        auto *move = dialog->addChoice(QStringLiteral("Move"), Qt::Key_M, FileConflictAction::Move, 0, 0);
        dialog->addChoice(QStringLiteral("Move all"), Qt::Key_L, FileConflictAction::Move, 0, 1, true);
        dialog->addChoice(QStringLiteral("Skip"), Qt::Key_S, FileConflictAction::Skip, 1, 0);
        dialog->addChoice(QStringLiteral("Skip all"), Qt::Key_E, FileConflictAction::Skip, 1, 1, true);
        return move;
    }, &all);
    aborted_ = action == FileConflictAction::Abort;
    if (all)
        moveReadOnly_ = action == FileConflictAction::Move;
    return action == FileConflictAction::Move;
}

bool FileConflicts::followLinks(const QString &path, const CancellationCheck &canceled)
{
    if (!followLinks_) {
        const auto action = ask(owner_, canceled, [path](ConflictDialog *dialog) {
            dialog->setWindowTitle(QStringLiteral("Follow symbolic links?"));
            dialog->addPath(QStringLiteral("Symbolic link: "), path);
            dialog->addPath({}, QStringLiteral("Apply to all links in this copy. Following links copies their targets, including files and folders outside the selection."));
            auto *preserve = dialog->addChoice(QStringLiteral("Copy as links"), Qt::Key_C, FileConflictAction::CopyLinks, 0, 0);
            dialog->addChoice(QStringLiteral("Follow links"), Qt::Key_F, FileConflictAction::FollowLinks, 0, 1);
            dialog->addChoice(QStringLiteral("Abort"), Qt::Key_A, FileConflictAction::Abort, 0, 2);
            return preserve;
        });
        aborted_ = action == FileConflictAction::Abort;
        followLinks_ = action == FileConflictAction::FollowLinks;
    }
    return *followLinks_;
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
        bool all = false;
        action = ask(owner_, canceled, [source, destination, batch](ConflictDialog *dialog) {
            return configureConflict(dialog, source, destination, batch);
        }, &all);
        if (all)
            remembered_ = action;
    }
    if (action == FileConflictAction::Abort)
        aborted_ = true;
    const QString target = action == FileConflictAction::RenameIncoming ? availableFileName(destination) : destination;
    return {target, action, {}};
}
