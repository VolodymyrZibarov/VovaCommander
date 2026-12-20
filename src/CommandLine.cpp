#include "CommandLine.h"

#include "NetworkTask.h"
#include "FileNames.h"

#include <QAbstractItemView>
#include <QCompleter>
#include <QDir>
#include <QDirListing>
#include <QFile>
#include <QFileInfo>
#include <QHBoxLayout>
#include <QJsonArray>
#include <QJsonDocument>
#include <QKeyEvent>
#include <QLineEdit>
#include <QPushButton>
#include <QRegularExpression>
#include <QSaveFile>
#include <QShortcut>
#include <QStandardPaths>
#include <QStringListModel>
#include <QTimer>

namespace {
constexpr qsizetype historyLimit = 10000;
constexpr qsizetype suggestionLimit = 20;

QString historyPath()
{
    return QDir(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation))
        .filePath(QStringLiteral("command-history.json"));
}

QRegularExpressionMatch matchCdCommand(const QString &text)
{
#ifdef Q_OS_WIN
    // CMD accepts a path immediately after cd when it starts with a path delimiter.
    static const QRegularExpression cd(QStringLiteral(R"re(^(\s*cd(?:\s+(?:/d\s+)?|(?=[\\/"]|[A-Za-z]:|\.\.?(?:[\\/]|$))))(.*)$)re"),
                                       QRegularExpression::CaseInsensitiveOption);
#else
    static const QRegularExpression cd(QStringLiteral(R"(^(\s*cd\s+(?:/d\s+)?)(.*)$)"),
                                       QRegularExpression::CaseInsensitiveOption);
#endif
    return cd.match(text);
}

QString resolveCdPath(const QString &path, const QString &directory)
{
    QString normalized = QDir::fromNativeSeparators(path);
#ifdef Q_OS_WIN
    // Preserve the UNC prefix, even if an extra separator was typed.
    while (normalized.startsWith(QStringLiteral("///")))
        normalized.remove(0, 1);
    if (normalized.startsWith(u'/') && !normalized.startsWith(QStringLiteral("//"))) {
        if (directory.startsWith(QStringLiteral("//")))
            normalized.prepend(directory.section(u'/', 0, 3));
        else if (directory.size() >= 2 && directory.at(1) == u':')
            normalized.prepend(directory.left(2));
    }
#else
    Q_UNUSED(directory);
#endif
    return normalized;
}
}

CommandLine::CommandLine(QWidget *parent)
    : QWidget(parent), input_(new QLineEdit(this)), run_(new QPushButton(QStringLiteral("Run"), this)),
      completer_(new QCompleter(this)), suggestions_(new QStringListModel(this)), saveTimer_(new QTimer(this))
{
    input_->setAccessibleName(QStringLiteral("Command line"));
    input_->setPlaceholderText(QStringLiteral("Command in active folder"));
    run_->setEnabled(false);
    completer_->setModel(suggestions_);
    completer_->setWidget(input_);
    completer_->setCompletionMode(QCompleter::UnfilteredPopupCompletion);
    completer_->setMaxVisibleItems(10);
    completer_->popup()->setAccessibleName(QStringLiteral("Command completions"));
    input_->installEventFilter(this);
    completer_->popup()->installEventFilter(this);
    connect(completer_, qOverload<const QString &>(&QCompleter::activated), input_, &QLineEdit::setText);

    QFile historyFile(historyPath());
    if (historyFile.open(QIODevice::ReadOnly)) {
        const auto entries = QJsonDocument::fromJson(historyFile.readAll()).array();
        for (const auto &entry : entries) {
            if (entry.isString())
                history_.append(entry.toString());
            if (history_.size() == historyLimit)
                break;
        }
    }
    saveTimer_->setSingleShot(true);
    connect(saveTimer_, &QTimer::timeout, this, &CommandLine::saveHistory);

    auto *layout = new QHBoxLayout(this);
    layout->setContentsMargins(2, 0, 2, 2);
    layout->setSpacing(3);
    layout->addWidget(input_, 1);
    layout->addWidget(run_);

    connect(input_, &QLineEdit::textChanged, this, [this](const QString &text) {
        run_->setEnabled(!text.trimmed().isEmpty());
    });
    connect(input_, &QLineEdit::textEdited, this, [this] { completePath(false); });
    connect(input_, &QLineEdit::returnPressed, this, &CommandLine::submitCommand);
    connect(run_, &QPushButton::clicked, this, &CommandLine::submitCommand);

    auto *escape = new QShortcut(QKeySequence(Qt::Key_Escape), this);
    escape->setContext(Qt::WidgetWithChildrenShortcut);
    connect(escape, &QShortcut::activated, this, &CommandLine::returnToPanelRequested);
    auto *historyShortcut = new QShortcut(QKeySequence(Qt::ControlModifier | Qt::Key_Down), input_);
    historyShortcut->setContext(Qt::WidgetShortcut);
    connect(historyShortcut, &QShortcut::activated, this, &CommandLine::showHistory);
}

CommandLine::~CommandLine()
{
    if (pathRequest_)
        pathRequest_->cancel();
    if (saveTimer_->isActive())
        saveHistory();
}

bool CommandLine::eventFilter(QObject *object, QEvent *event)
{
    auto *popup = completer_->popup();
    if ((object == input_ || object == popup)
        && (event->type() == QEvent::ShortcutOverride || event->type() == QEvent::KeyPress)) {
        auto *key = static_cast<QKeyEvent *>(event);
        // Claim Escape before the command line's return-to-pane shortcut can fire.
        const bool plain = !(key->modifiers() & ~Qt::KeypadModifier);
        const bool dismiss = popup->isVisible() && key->key() == Qt::Key_Escape;
        const bool leaveEmpty = !popup->isVisible() && input_->text().isEmpty()
            && (key->key() == Qt::Key_Up || key->key() == Qt::Key_Down);
        if (plain && (dismiss || leaveEmpty)) {
            key->accept();
            if (event->type() == QEvent::KeyPress) {
                if (pathRequest_)
                    pathRequest_->cancel();
                if (dismiss) {
                    popup->hide();
                    input_->setFocus();
                } else {
                    emit returnToPanelRequested();
                }
            }
            return true;
        }
        const bool submit = key->key() == Qt::Key_Return || key->key() == Qt::Key_Enter;
        if (submit && (key->modifiers() & ~Qt::KeypadModifier) == Qt::ControlModifier) {
            key->accept();
            if (event->type() == QEvent::KeyPress) {
                popup->hide();
                emit insertNameRequested();
            }
            return true;
        }
        const bool insert = key->key() == Qt::Key_Tab;
        const QModelIndex current = popup->currentIndex();
        if (popup->isVisible() && (submit || insert) && current.isValid() && plain) {
            key->accept();
            if (event->type() == QEvent::KeyPress) {
                const QString command = current.data(Qt::DisplayRole).toString();
                popup->hide();
                if (pathRequest_)
                    pathRequest_->cancel();
                input_->setText(command);
                input_->setCursorPosition(command.size() - completionTail_);
                input_->setFocus();
                if (submit)
                    submitCommand();
            }
            return true;
        }
        if (insert && key->modifiers() == Qt::NoModifier) {
            key->accept();
            if (event->type() == QEvent::KeyPress)
                completePath(true);
            return true;
        }
    }
    return QWidget::eventFilter(object, event);
}

void CommandLine::submitCommand()
{
    if (!run_->isEnabled())
        return;
    if (pathRequest_)
        pathRequest_->cancel();
    const QString command = input_->text();
    const QString key = command.trimmed();
    history_.removeAll(key);
    history_.prepend(key);
    if (history_.size() > historyLimit)
        history_.removeLast();
    saveTimer_->start(300);
    emit runRequested(command);
}

void CommandLine::setDirectory(const QString &directory)
{
    if (directory_ != directory) {
        completer_->popup()->hide();
        if (pathRequest_)
            pathRequest_->cancel();
    }
    directory_ = directory;
}

QString CommandLine::directoryCommandPath(const QString &command) const
{
    const auto match = matchCdCommand(command.trimmed());
    if (!match.hasMatch())
        return {};
    static const QRegularExpression pathPattern(QStringLiteral(R"re(^(?:"([^"]+)"|([^&|<>"]+))$)re"));
    const auto path = pathPattern.match(match.captured(2));
    if (!path.hasMatch())
        return {};
    return resolveCdPath(path.captured(1).isEmpty() ? path.captured(2).trimmed() : path.captured(1), directory_);
}

void CommandLine::saveHistory() const
{
    const QString path = historyPath();
    QDir().mkpath(QFileInfo(path).absolutePath());
    QSaveFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return;
    const QByteArray data = QJsonDocument(QJsonArray::fromStringList(history_)).toJson(QJsonDocument::Compact);
    if (file.write(data) == data.size())
        file.commit();
}

void CommandLine::showHistory()
{
    if (pathRequest_)
        pathRequest_->cancel();
    QStringList matches;
    const QString prefix = input_->text().left(input_->hasSelectedText() ? input_->selectionStart()
                                                                         : input_->cursorPosition());
    for (const QString &command : history_) {
        if (command.startsWith(prefix, Qt::CaseInsensitive))
            matches.append(command);
        if (matches.size() == suggestionLimit)
            break;
    }
    showingHistory_ = true;
    completionTail_ = 0;
    showCompletions(matches);
}

void CommandLine::completePath(bool onTab)
{
    if (pathRequest_)
        pathRequest_->cancel();
    auto *popup = completer_->popup();
    const bool filtering = popup->isVisible() && !showingHistory_;
    showingHistory_ = false;
    popup->hide();
    if (directory_.isEmpty() || isNetworkContainer(directory_))
        return;

    const QString text = input_->text();
    const int cursor = input_->cursorPosition();
    const QString before = text.left(cursor);
    const auto cd = matchCdCommand(before);
    const bool foldersOnly = cd.hasMatch();
    int start = 0;
    int end = cursor;
    if (foldersOnly) {
        start = cd.capturedStart(2);
        end = text.size();
    } else {
        // Split only on whitespace outside quotes, preserving other arguments.
        bool inside = false;
        for (int i = 0; i < text.size(); ++i) {
            if (text[i] == u'"')
                inside = !inside;
            if (!inside && text[i].isSpace()) {
                if (i < cursor)
                    start = i + 1;
                else
                    break;
            }
            if (i >= cursor)
                end = i + 1;
        }
    }
    const QString prefix = text.left(start);
    const QString tail = text.mid(end);
    const bool executablesOnly = !foldersOnly && prefix.trimmed().isEmpty();
    QString typed = before.mid(start);
    const bool quoted = typed.startsWith(u'"');
    if (quoted)
        typed.remove(0, 1);
    if (typed.endsWith(u'"')) {
        if (!onTab)
            return;
        typed.chop(1);
    }
    const QString path = QDir::fromNativeSeparators(typed);
    const auto separator = path.lastIndexOf(u'/');
    // Keep inline completion for explicit cd paths. Tab starts a plain name lookup.
    if (!onTab && !filtering && (!foldersOnly || separator < 0 || cursor != text.size()))
        return;
    const QString parentPrefix = path.left(separator + 1);
    const QString leaf = path.mid(separator + 1);
    const QString parent = parentPrefix.isEmpty() ? directory_
        : QDir(directory_).absoluteFilePath(resolveCdPath(parentPrefix, directory_));
#ifdef Q_OS_WIN
    constexpr auto sensitivity = Qt::CaseInsensitive;
#else
    constexpr auto sensitivity = Qt::CaseSensitive;
#endif
    const auto list = [=](const auto &canceled) {
        QStringList results;
        using Flag = QDirListing::IteratorFlag;
        auto flags = Flag::IncludeHidden | Flag::ResolveSymlinks;
        if (foldersOnly)
            flags |= Flag::DirsOnly;
        for (const auto &entry : QDirListing(parent, flags)) {
            if (canceled())
                break;
            if (!entry.fileName().startsWith(leaf, sensitivity))
                continue;
            if (executablesOnly && !executableFile(entry.fileInfo()))
                continue;
            QString name = QDir::toNativeSeparators(parentPrefix + entry.fileName());
#ifdef Q_OS_LINUX
            if (executablesOnly && parentPrefix.isEmpty())
                name.prepend(QStringLiteral("./"));
#endif
            static const QRegularExpression special(QStringLiteral(R"re([\s&|<>^();$'"\x60*?!])re"));
            if (quoted || name.contains(special)) {
#ifdef Q_OS_LINUX
                if (!foldersOnly) {
                    name.replace(u'\\', QStringLiteral("\\\\"));
                    name.replace(u'"', QStringLiteral("\\\""));
                    name.replace(u'$', QStringLiteral("\\$"));
                    name.replace(u'\x60', QStringLiteral("\\\x60"));
                }
#endif
                name = u'"' + name + u'"';
            }
            results.append(prefix + name + tail);
        }
        results.sort(sensitivity);
        return results;
    };
    const auto display = [this, text, cursor, tail, onTab](const QStringList &matches) {
        if (input_->text() != text || input_->cursorPosition() != cursor || !input_->hasFocus())
            return;
        completionTail_ = tail.size();
        if (matches.size() == 1) {
            const QString &match = matches.constFirst();
            input_->setText(match);
            input_->setCursorPosition(match.size() - completionTail_);
            if (!onTab && tail.isEmpty() && match.startsWith(text, sensitivity))
                input_->setSelection(text.size(), match.size() - text.size());
        } else {
            showCompletions(matches);
        }
    };
    if (isNetworkPath(parent))
        pathRequest_ = startTask<QStringList>(this, QStringLiteral("Looking up names…"), list, display);
    else
        display(list([] { return false; }));
}

void CommandLine::showCompletions(const QStringList &choices)
{
    suggestions_->setStringList(choices);
    if (choices.isEmpty()) {
        completer_->popup()->hide();
    } else {
        completer_->setCompletionPrefix({});
        completer_->complete();
        auto *popup = completer_->popup();
        popup->setCurrentIndex(popup->model()->index(0, 0));
    }
}

void CommandLine::typeText(const QString &text)
{
    input_->setFocus();
    input_->insert(text);
}

void CommandLine::acceptCommand(const QString &command)
{
    if (input_->text() != command)
        return;
    input_->clear();
    input_->setFocus();
}
