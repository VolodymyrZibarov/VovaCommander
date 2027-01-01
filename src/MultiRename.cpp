#include "MultiRename.h"

#include "FileConflicts.h"
#include "FileNames.h"
#include "FilePanel.h"

#include <QComboBox>
#include <QDialogButtonBox>
#include <QDir>
#include <QGridLayout>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QProgressDialog>
#include <atomic>
#include <QMap>
#include <QSpinBox>
#include <QTreeWidget>
#include <QUuid>

QString RenamePattern::expand(const QFileInfo &item, qsizetype index) const
{
    const auto original = item.fileName();
    const auto dot = item.isDir() ? -1 : original.lastIndexOf(u'.');
    const auto base = dot > 0 ? original.left(dot) : original;
    const auto ext = dot > 0 ? original.mid(dot + 1) : QString();
    const auto number = QString::number(first + qint64(index) * step).rightJustified(digits, u'0');
    const auto render = [&](const QString &mask) {
        static const QRegularExpression tokens(QStringLiteral(R"(\[(N|E|C)(?:([1-9]\d{0,5})(?:-([1-9]\d{0,5}))?)?\])"));
        QString output;
        qsizetype offset = 0;
        auto matches = tokens.globalMatch(mask);
        while (matches.hasNext()) {
            const auto token = matches.next();
            output += mask.mid(offset, token.capturedStart() - offset);
            const auto kind = token.captured(1);
            QString value = kind == u"N" ? base : kind == u"E" ? ext : number;
            if (token.hasCaptured(2)) {
                const int start = token.captured(2).toInt();
                const int end = token.hasCaptured(3) ? token.captured(3).toInt() : start;
                value = value.mid(start - 1, qMax(0, end - start + 1));
            }
            output += value;
            offset = token.capturedEnd();
        }
        return output + mask.mid(offset);
    };
    QString result = render(name);
    const QString suffix = render(extension);
    if (!suffix.isEmpty())
        result += u'.' + suffix;
    if (!find.isEmpty())
        result.replace(find, replacement);
    return letterCase == Upper ? result.toUpper() : letterCase == Lower ? result.toLower() : result;
}

void RenamedItems::add(const QFileInfo &item, const QString &name)
{
    if (name == item.fileName())
        return;
    names.insert(item.absoluteFilePath(), name);
    includesFolders |= item.isDir();
}

QString RenamedItems::updatedPath(const QString &path) const
{
    // Use original prefixes throughout so swaps and nested changes apply only once.
    QString result = path;
    qsizetype end = path.size();
    while (end > 0) {
        const qsizetype start = path.lastIndexOf(u'/', end - 1) + 1;
        const auto it = names.constFind(path.left(end));
        if (it != names.cend())
            result.replace(start, end - start, it.value());
        if (!includesFolders)
            break;
        end = start - 1;
    }
    return result;
}

bool RenamedItems::update(QFileInfo &item) const
{
    const auto path = updatedPath(item.absoluteFilePath());
    if (path == item.absoluteFilePath())
        return false;
    item.setFile(path);
    return true;
}

static QString nameKey(const QFileInfo &item, const QString &name)
{
    return item.absoluteDir().filePath(name.toCaseFolded());
}

QString applyNames(const QList<QFileInfo> &items, const QStringList &names, const std::function<bool()> &stop)
{
    if (items.isEmpty() || items.size() != names.size())
        return QStringLiteral("Invalid selection.");
    QSet<QString> originals, outputs;
    for (const auto &item : items) {
        if (stop && stop())
            return {};
        if (!hasFileSystemEntry(item.absoluteFilePath()))
            return QStringLiteral("The selection changed. Refresh and try again.");
        originals.insert(nameKey(item, item.fileName()));
    }
    struct Change { QString from, temporary, to; };
    QMap<QString, QList<Change>> groups;
    for (qsizetype i = 0; i < names.size(); ++i) {
        const auto folder = items[i].absoluteDir();
        const auto key = nameKey(items[i], names[i]);
        const auto target = folder.filePath(names[i]);
        if (!validName(names[i]) || outputs.contains(key)
            || (!originals.contains(key) && hasFileSystemEntry(target)))
            return QStringLiteral("Invalid, duplicate or occupied name: %1").arg(names[i]);
        outputs.insert(key);
        if (items[i].fileName() != names[i])
            groups[folder.path()].append(Change{items[i].absoluteFilePath(), folder.filePath(QUuid::createUuid().toString()), target});
    }

    // Two passes permit swaps and case-only changes without replacing any file.
    QList<QPair<QString, QString>> undo;
    // Descending paths finish children before their parent is renamed.
    auto group = groups.cend();
    while (group != groups.cbegin()) {
        const auto &changes = (--group).value();
        for (bool publish : {false, true}) {
            for (const auto &change : changes) {
                const auto &from = publish ? change.temporary : change.from;
                const auto &to = publish ? change.to : change.temporary;
                const bool canceled = stop && stop();
                const auto result = canceled ? RenameAttempt{RenameStatus::Failed, {}} : tryDirectRename(from, to);
                if (result.status != RenameStatus::Renamed) {
                    QString error = canceled ? QString() : QStringLiteral("Cannot rename %1. %2").arg(change.from, result.error);
                    for (auto it = undo.crbegin(); it != undo.crend(); ++it) {
                        if (tryDirectRename(it->first, it->second).status != RenameStatus::Renamed)
                            error += QStringLiteral("\nCould not restore %1 from %2").arg(it->second, it->first);
                    }
                    return error;
                }
                undo.append({to, from});
            }
        }
    }
    return {};
}

RenamedItems multiRename(FilePanel *panel)
{
    const auto items = panel->selectedItems();
    if (items.isEmpty()) {
        QMessageBox::information(panel, QStringLiteral("Multi-rename"), QStringLiteral("Select files or folders first."));
        return {};
    }
    QDialog dialog(panel);
    dialog.setWindowTitle(QStringLiteral("Multi-rename"));
    dialog.resize(760, 480);
    auto *grid = new QGridLayout(&dialog);
    auto *name = new QLineEdit(QStringLiteral("[N]"));
    auto *extension = new QLineEdit(QStringLiteral("[E]"));
    auto *find = new QLineEdit;
    auto *replace = new QLineEdit;
    const auto field = [&](int row, int col, const QString &title, QWidget *widget) {
        grid->addWidget(new QLabel(title), row, col);
        grid->addWidget(widget, row, col + 1);
    };
    field(0, 0, QStringLiteral("Name"), name);
    field(0, 2, QStringLiteral("Extension"), extension);
    field(1, 0, QStringLiteral("Find"), find);
    field(1, 2, QStringLiteral("Replace with"), replace);
    auto *counter = new QHBoxLayout;
    const auto number = [&](const QString &label, int min, int max) {
        auto *spin = new QSpinBox;
        spin->setRange(min, max);
        spin->setValue(1);
        counter->addWidget(new QLabel(label));
        counter->addWidget(spin);
        return spin;
    };
    auto *first = number(QStringLiteral("Start"), 0, 999999999);
    auto *step = number(QStringLiteral("Step"), 1, 999999);
    auto *digits = number(QStringLiteral("Digits"), 1, 12);
    auto *letterCase = new QComboBox;
    letterCase->addItems({QStringLiteral("Keep case"), QStringLiteral("UPPERCASE"), QStringLiteral("lowercase")});
    counter->addWidget(letterCase);
    grid->addLayout(counter, 2, 0, 1, 4);
    grid->addWidget(new QLabel(QStringLiteral("[N] Name     [N1-3] First three characters     [E] Extension     [C] Counter")), 3, 0, 1, 4);
    auto *preview = new QTreeWidget;
    preview->setRootIsDecorated(false);
    preview->setHeaderLabels({QStringLiteral("Current name"), QStringLiteral("New name")});
    if (panel->resultView()) {
        preview->setHeaderLabels({QStringLiteral("Current name"), QStringLiteral("New name"), QStringLiteral("Folder")});
        preview->setTextElideMode(Qt::ElideMiddle);
    }
    preview->header()->setSectionResizeMode(QHeaderView::Stretch);
    grid->addWidget(preview, 4, 0, 1, 4);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    auto *apply = buttons->button(QDialogButtonBox::Ok);
    apply->setText(QStringLiteral("Rename"));
    auto *status = new QLabel;
    grid->addWidget(status, 5, 0, 1, 2);
    grid->addWidget(buttons, 5, 2, 1, 2);
    QStringList names;
    const auto update = [&] {
        const RenamePattern pattern{name->text(), extension->text(), find->text(), replace->text(),
                                    first->value(), step->value(), digits->value(),
                                    RenamePattern::Case(letterCase->currentIndex())};
        preview->clear();
        names.clear();
        QSet<QString> seen;
        bool valid = true;
        int changed = 0;
        for (const auto &item : items) {
            const auto next = pattern.expand(item, names.size());
            names.append(next);
            auto *row = new QTreeWidgetItem(preview, {item.fileName(), next});
            if (panel->resultView()) {
                row->setText(2, QDir::toNativeSeparators(item.absolutePath()));
                row->setToolTip(2, row->text(2));
            }
            const auto key = nameKey(item, next);
            if (!validName(next) || seen.contains(key)) {
                row->setForeground(1, QColor(225, 90, 65));
                valid = false;
            }
            seen.insert(key);
            changed += item.fileName() != next;
        }
        status->setText(valid ? QStringLiteral("Names to change: %1").arg(changed)
                              : QStringLiteral("Invalid or duplicate names"));
        apply->setEnabled(valid && changed);
    };
    for (auto *edit : {name, extension, find, replace})
        QObject::connect(edit, &QLineEdit::textChanged, &dialog, update);
    for (auto *spin : {first, step, digits})
        QObject::connect(spin, &QSpinBox::valueChanged, &dialog, update);
    QObject::connect(letterCase, &QComboBox::currentIndexChanged, &dialog, update);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    update();
    name->selectAll();
    if (dialog.exec() != QDialog::Accepted)
        return {};
    auto *owner = panel->window();
    QProgressDialog progress(QStringLiteral("Renaming items..."), QStringLiteral("Cancel"), 0, 0, owner);
    progress.setWindowModality(Qt::WindowModal);
    progress.setMinimumDuration(0);
    std::atomic_bool canceled = false;
    QFutureWatcher<QString> watcher;
    QEventLoop loop;
    QObject::connect(&progress, &QProgressDialog::canceled, &loop, [&] { canceled = true; });
    QObject::connect(&watcher, &QFutureWatcher<QString>::finished, &loop, &QEventLoop::quit);
    RenamedItems renamed;
    for (qsizetype i = 0; i < items.size(); ++i)
        renamed.add(items.at(i), names.at(i));
    bool stopped = false;
    watcher.setFuture(QtConcurrent::run([&] {
        return applyNames(items, names, [&] { stopped = canceled.load(); return stopped; });
    }));
    progress.show();
    loop.exec();
    progress.hide();
    for (auto *pane : owner->findChildren<FilePanel *>())
        pane->refreshNetworkDirectory();
    if (!watcher.result().isEmpty()) {
        QMessageBox::warning(owner, QStringLiteral("Multi-rename"), watcher.result());
        return {};
    }
    return stopped ? RenamedItems{} : renamed;
}
