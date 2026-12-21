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
#ifdef Q_OS_WIN
#include <QMessageBox>
#include <QScopeGuard>
#include <qt_windows.h>
#include <restartmanager.h>
#include <system_error>
#endif
#include <QPushButton>
#include <QVBoxLayout>
#include <QWaitCondition>

#include <filesystem>
#include <memory>

namespace {

#ifdef Q_OS_WIN
bool accessFailure(const QString &reason)
{
    // QFile and the native transfer helpers use different localized error formatters.
    const QString message = reason.trimmed();
    for (const int code : {ERROR_ACCESS_DENIED, ERROR_SHARING_VIOLATION, ERROR_LOCK_VIOLATION, ERROR_USER_MAPPED_FILE}) {
        if (message.endsWith(qt_error_string(code).trimmed())
            || message.endsWith(QString::fromLocal8Bit(std::system_category().message(code)).trimmed()))
            return true;
    }
    return false;
}

QStringList fileUsers(const QString &path)
{
    DWORD session = 0;
    WCHAR key[CCH_RM_SESSION_KEY + 1]{};
    if (RmStartSession(&session, 0, key) != ERROR_SUCCESS)
        return {};
    const auto end = qScopeGuard([session] { RmEndSession(session); });
    const auto native = QDir::toNativeSeparators(path).toStdWString();
    LPCWSTR name = native.c_str();
    if (RmRegisterResources(session, 1, &name, 0, nullptr, 0, nullptr) != ERROR_SUCCESS)
        return {};

    QList<RM_PROCESS_INFO> processes;
    // The list can grow between the size query and the second call.
    for (int attempt = 0; attempt < 4; ++attempt) {
        UINT needed = 0, count = UINT(processes.size());
        DWORD reasons = 0;
        const DWORD status = RmGetList(session, &needed, &count,
                                       count ? processes.data() : nullptr, &reasons);
        if (status == ERROR_MORE_DATA) {
            processes.resize(needed);
            continue;
        }
        if (status != ERROR_SUCCESS)
            return {};
        QStringList users;
        for (UINT i = 0; i < count; ++i) {
            const auto &process = processes.at(i);
            const auto app = QString::fromWCharArray(process.strAppName);
            users.append(QStringLiteral("%1 (PID %2)").arg(app.isEmpty() ? QStringLiteral("Process") : app)
                             .arg(process.Process.dwProcessId));
        }
        return users;
    }
    return {};
}

void showFileUsers(QWidget *parent, const QStringList &paths)
{
    auto *box = new QMessageBox(QMessageBox::Information, QStringLiteral("Processes using the file"),
                                QStringLiteral("Checking for processes..."), QMessageBox::Ok, parent);
    box->setAttribute(Qt::WA_DeleteOnClose);
    box->setTextFormat(Qt::PlainText);
    box->setTextInteractionFlags(Qt::TextSelectableByMouse);
    box->open();
    startTask<QStringList>(box, {}, [paths](const auto &canceled) {
        QStringList results;
        for (const auto &path : paths) {
            if (canceled())
                break;
            const auto users = fileUsers(path);
            if (!users.isEmpty())
                results.append(QDir::toNativeSeparators(path) + u'\n' + users.join(u'\n'));
        }
        return results;
    }, [box](const QStringList &results) {
        box->setText(results.isEmpty() ? QStringLiteral("Could not detect the owning process.")
                                      : results.join(QStringLiteral("\n\n")));
    });
}
#endif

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

    QPushButton *addButton(const QString &text, Qt::Key key, int row, int column)
    {
        const QString mnemonic = QKeySequence(key).toString();
        auto *button = new QPushButton(QStringLiteral("%1 (&%2)").arg(text, mnemonic), this);
        buttons_->addWidget(button, row, column);
        button->installEventFilter(this);
        shortcuts_.insert(key, button);
        return button;
    }

    QPushButton *addChoice(const QString &text, Qt::Key key, FileConflictAction action,
                           int row, int column, bool all = false)
    {
        auto *button = addButton(text, key, row, column);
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
    handleFailure(path, reason, canceled, false, {});
}

bool FileConflicts::runWithRetry(const QString &path, const CancellationCheck &canceled,
                                 const std::function<QString()> &attempt, const QString &destination)
{
    while (!aborted_ && !canceled()) {
        const QString error = attempt();
        if (error.isEmpty())
            return !canceled();
        if (!handleFailure(path, error, canceled, true, destination))
            break;
    }
    return false;
}

bool FileConflicts::handleFailure(const QString &path, const QString &reason, const CancellationCheck &canceled,
                                  bool retryable, const QString &destination)
{
    if (aborted_ || canceled())
        return false;
    if (!skipErrors_) {
        const auto action = ask(owner_, canceled, [=, title = failureTitle_](ConflictDialog *dialog) {
            dialog->setWindowTitle(title);
            dialog->addPath({}, path);
            if (!destination.isEmpty())
                dialog->addPath(QStringLiteral("Destination: "), destination);
            dialog->addPath({}, reason);
            const int row = retryable ? 1 : 0;
            auto *skip = dialog->addChoice(QStringLiteral("Skip"), Qt::Key_S, FileConflictAction::Skip, row, 0);
            dialog->addChoice(QStringLiteral("Skip all"), Qt::Key_L, FileConflictAction::Skip, row, 1, true);
            dialog->addChoice(QStringLiteral("Abort"), Qt::Key_A, FileConflictAction::Abort, row, 2);
            if (!retryable)
                return skip;
#ifdef Q_OS_WIN
            if (accessFailure(reason)) {
                QStringList paths{path};
                if (!destination.isEmpty())
                    paths.append(destination);
                auto *show = dialog->addButton(QStringLiteral("Show process"), Qt::Key_P, 0, 1);
                QObject::connect(show, &QPushButton::clicked, dialog, [dialog, paths] { showFileUsers(dialog, paths); });
            }
#endif
            return dialog->addChoice(QStringLiteral("Retry"), Qt::Key_R, FileConflictAction::Retry, 0, 0);
        }, &skipErrors_);
        if (action == FileConflictAction::Retry)
            return true;
        aborted_ = action == FileConflictAction::Abort;
    }
    recordFailure(path, reason);
    return false;
}

void FileConflicts::recordFailure(const QString &path, const QString &reason)
{
    QString label = reason.trimmed();
    if (label.endsWith(u'.'))
        label.chop(1);
    failures_.append(QStringLiteral("%1: %2").arg(label, QDir::toNativeSeparators(path)));
}

bool FileConflicts::confirmReadOnly(const QString &path, ReadOnlyConflict conflict, const CancellationCheck &canceled)
{
    if (aborted_ || canceled())
        return false;
    if (readOnlyDecision_.has_value())
        return *readOnlyDecision_;
    bool all = false;
    const auto action = ask(owner_, canceled, [path, conflict](ConflictDialog *dialog) {
        QString verb;
        Qt::Key key;
        if (conflict == ReadOnlyConflict::Delete || conflict == ReadOnlyConflict::Trash) {
            verb = QStringLiteral("Remove");
            key = Qt::Key_R;
            dialog->setWindowTitle(QStringLiteral("Remove read-only file"));
            dialog->addPath(QStringLiteral("The file is read-only: "), path);
            dialog->addPath(conflict == ReadOnlyConflict::Trash ? QStringLiteral("Move this file to the trash?")
                                                                : QStringLiteral("Permanently delete this file?"), {});
        } else if (conflict == ReadOnlyConflict::CopyDestination) {
            verb = QStringLiteral("Overwrite");
            key = Qt::Key_Y;
            dialog->setWindowTitle(QStringLiteral("Overwrite read-only file"));
            dialog->addPath(QStringLiteral("The destination file is read-only: "), path);
            dialog->addPath(QStringLiteral("Overwrite this file?"), {});
        } else {
            verb = QStringLiteral("Move");
            key = Qt::Key_M;
            const bool destination = conflict == ReadOnlyConflict::MoveDestination;
            dialog->setWindowTitle(QStringLiteral("Move read-only file"));
            dialog->addPath(destination ? QStringLiteral("The destination file is read-only: ")
                                        : QStringLiteral("The source file is read-only: "), path);
            dialog->addPath(destination ? QStringLiteral("Allow the move to replace this file?")
                                        : QStringLiteral("Allow the move and keep the file read-only at its destination?"), {});
        }
        auto *proceed = dialog->addChoice(verb, key, FileConflictAction::Proceed, 0, 0);
        dialog->addChoice(verb + QStringLiteral(" all"), Qt::Key_L, FileConflictAction::Proceed, 0, 1, true);
        dialog->addChoice(QStringLiteral("Skip"), Qt::Key_S, FileConflictAction::Skip, 1, 0);
        dialog->addChoice(QStringLiteral("Skip all"), Qt::Key_E, FileConflictAction::Skip, 1, 1, true);
        return proceed;
    }, &all);
    aborted_ = action == FileConflictAction::Abort;
    if (all)
        readOnlyDecision_ = action == FileConflictAction::Proceed;
    return action == FileConflictAction::Proceed;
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
    const QFileInfo input(source);
    std::error_code error;
#ifdef Q_OS_LINUX
    const bool link = existing.isSymLink();
#else
    const bool link = false;
#endif
    if (link) {
        // Compare the names and parent directories without following the final link.
        if (input.fileName() == existing.fileName()
            && std::filesystem::equivalent(input.filesystemAbsolutePath(), existing.filesystemAbsolutePath(), error))
            return {destination, FileConflictAction::Skip, QStringLiteral("The source and destination are the same link.")};
    } else {
        if (existing.isDir() || existing.isJunction())
            return {destination, FileConflictAction::Skip, QStringLiteral("The destination name belongs to a folder.")};
        if (!existing.isFile())
            return {destination, FileConflictAction::Skip, QStringLiteral("Unsupported destination file type.")};
        if (std::filesystem::equivalent(input.filesystemAbsoluteFilePath(), existing.filesystemAbsoluteFilePath(), error))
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
    return {target, action, {}, link};
}
