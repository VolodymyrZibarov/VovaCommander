#include "CommandLine.h"

#include "NetworkTask.h"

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
    connect(input_, &QLineEdit::textEdited, this, &CommandLine::completePath);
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
        if (popup->isVisible() && (submit || insert) && current.isValid()
            && (key->modifiers() == Qt::NoModifier || key->modifiers() == Qt::KeypadModifier)) {
            key->accept();
            if (event->type() == QEvent::KeyPress) {
                const QString command = current.data(Qt::DisplayRole).toString();
                popup->hide();
                if (pathRequest_)
                    pathRequest_->cancel();
                input_->setText(command);
                input_->setFocus();
                if (submit)
                    submitCommand();
            }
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
    if (directory_ != directory && pathRequest_)
        pathRequest_->cancel();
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
    showCompletions(matches);
    if (!matches.isEmpty()) {
        auto *popup = completer_->popup();
        popup->setCurrentIndex(popup->model()->index(0, 0));
    }
}

void CommandLine::completePath(const QString &text)
{
    if (pathRequest_)
        pathRequest_->cancel();
    completer_->popup()->hide();

    const auto match = matchCdCommand(text);
    if (!match.hasMatch() || input_->cursorPosition() != text.size())
        return;

    QString typedPath = match.captured(2);
    const bool quoted = typedPath.startsWith(u'"');
    if (quoted)
        typedPath.remove(0, 1);
    if (typedPath.endsWith(u'"'))
        return;

    const QString path = QDir::fromNativeSeparators(typedPath);
    const qsizetype separator = path.lastIndexOf(u'/');
    const QString parentPrefix = path.left(separator + 1);
    const QString leaf = path.mid(separator + 1);
    const QString parent = QDir(directory_).absoluteFilePath(resolveCdPath(parentPrefix, directory_));
    const QString prefix = match.captured(1);
    const auto listFolders = [parent, parentPrefix, leaf, prefix, quoted](const auto &canceled) {
        QStringList results;
        for (const auto &entry : QDirListing(parent, QDirListing::IteratorFlag::DirsOnly
                                           | QDirListing::IteratorFlag::IncludeHidden
                                           | QDirListing::IteratorFlag::ResolveSymlinks)) {
            if (canceled())
                break;
            if (!entry.fileName().startsWith(leaf, Qt::CaseInsensitive))
                continue;
            const QString name = QDir::toNativeSeparators(parentPrefix + entry.fileName());
            results.append(prefix + (quoted || name.contains(u' ') ? u'"' + name + u'"' : name));
        }
        results.sort(Qt::CaseInsensitive);
        return results;
    };
    const auto display = [this, text](const QStringList &matches) {
        if (input_->text() != text || !input_->hasFocus())
            return;
        if (matches.size() == 1) {
            const QString &match = matches.constFirst();
            input_->setText(match);
            if (match.startsWith(text, Qt::CaseInsensitive))
                input_->setSelection(text.size(), match.size() - text.size());
        } else {
            showCompletions(matches);
        }
    };
    if (isNetworkPath(parent))
        pathRequest_ = startTask<QStringList>(this, QStringLiteral("Looking up folders…"), listFolders, display);
    else
        display(listFolders([] { return false; }));
}

void CommandLine::showCompletions(const QStringList &choices)
{
    suggestions_->setStringList(choices);
    if (choices.isEmpty()) {
        completer_->popup()->hide();
    } else {
        completer_->setCompletionPrefix({});
        completer_->complete();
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
