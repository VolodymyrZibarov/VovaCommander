#include "FileSearch.h"

#include "FilePanel.h"
#include "NetworkTask.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QHeaderView>
#include <QProgressBar>
#include <QStringDecoder>
#include <QTabBar>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>
#include <atomic>
#include <memory>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <filesystem>
#include <limits>

namespace {

enum class SearchType { All, Folders, Files };

struct Criteria
{
    QRegularExpression name;
    QString text;
    Qt::CaseSensitivity sensitivity;
    qint64 minimum;
    qint64 maximum;
    QDate from;
    QDate through;
    SearchType type;
};

struct Results
{
    QList<QFileInfo> files;
    DetailsByPath details;
    int unreadable = 0;
};

QRegularExpression filenamePattern(const QString &mask)
{
    // A plain name fragment matches anywhere. Explicit wildcard patterns keep their existing semantics.
    if (!mask.contains(u'*') && !mask.contains(u'?') && !mask.contains(u'['))
        return QRegularExpression(QRegularExpression::escape(mask), QRegularExpression::CaseInsensitiveOption);
    return QRegularExpression::fromWildcard(mask, Qt::CaseInsensitive);
}

bool containsText(const QString &path, const Criteria &filter, const CancellationCheck &stop, Results &results)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        ++results.unreadable;
        return false;
    }
    QStringDecoder decoder(QStringDecoder::Utf8, QStringConverter::Flag::ConvertInitialBom);
    QString tail;
    while (!stop()) {
        const auto block = file.read(64 * 1024);
        if (file.error() != QFile::NoError) {
            ++results.unreadable;
            break;
        }
        if (block.isEmpty())
            break;
        tail += decoder(block);
        if (tail.contains(filter.text, filter.sensitivity))
            return true;
        tail = tail.right(filter.text.size() - 1);
    }
    return false;
}

struct SearchProgress
{
    std::atomic_int found = 0;
    std::atomic_int processed = 0;
    std::atomic_bool counting = true;
};

Results search(const QString &root, const Criteria &filter, SearchProgress &progress, const CancellationCheck &stop)
{
    Results results;
    QStringList pending{root}, paths;
    // Shares supply the details with the listing. Other folders read them as needed.
    const auto examine = [&](const QFileInfo &item, const ItemDetails *known) {
        const bool folderMatch = known ? known->folder : item.isDir();
        if (folderMatch) {
            pending.append(item.absoluteFilePath());
            if (filter.type == SearchType::Files)
                return;
        } else if (filter.type == SearchType::Folders || !(known ? known->file : item.isFile())) {
            return;
        }
        if (filter.text.isEmpty())
            ++progress.processed;
        if (!filter.name.match(item.fileName()).hasMatch())
            return;
        const qint64 size = folderMatch ? 0 : known ? known->size : item.size();
        if (!folderMatch && (size < filter.minimum || size > filter.maximum))
            return;
        const auto date = (known ? known->modified : item.lastModified()).date();
        if ((filter.from.isValid() && date < filter.from)
            || (filter.through.isValid() && date > filter.through))
            return;
        if (known)
            results.details.insert(item.absoluteFilePath(), *known);
        if (filter.text.isEmpty()) {
            results.files.append(item);
        } else {
            paths.append(item.absoluteFilePath());
            ++progress.found;
        }
    };
    while (!pending.isEmpty() && !stop()) {
        const QString path = pending.takeLast();
        if (listsInOneRequest(path)) {
            const auto listing = readShareFolder(path, stop);
            for (const auto &entry : listing.entries) {
                if (stop())
                    break;
                examine(QFileInfo(path + u'/' + entry.name), &entry.details);
            }
            if (!listing.error.isEmpty())
                ++results.unreadable;
            continue;
        }
        std::error_code error;
        std::filesystem::directory_iterator child(QFileInfo(path).filesystemAbsoluteFilePath(), error), end;
        for (; !error && child != end && !stop(); child.increment(error)) {
            const QFileInfo item(child->path());
            if (!item.isSymLink() && !item.isJunction())
                examine(item, nullptr);
        }
        if (error)
            ++results.unreadable;
    }
    if (filter.text.isEmpty())
        return results;
    progress.counting = false;
    for (const auto &path : paths) {
        if (stop())
            break;
        const QFileInfo item(path);
        if (!item.isFile() || item.isSymLink() || item.isJunction()) {
            ++results.unreadable;
        } else if (containsText(path, filter, stop, results)) {
            results.files.append(item);
        }
        ++progress.processed;
    }
    return results;
}

}

void findFiles(FilePanel *panel, SearchSession &session)
{
    const auto root = panel->directory();
    if (root.isEmpty())
        return;
    QDialog dialog(panel);
    dialog.setWindowTitle(QStringLiteral("Find files"));
    dialog.resize(700, 500);
    auto *layout = new QGridLayout(&dialog);
    auto *location = new QLabel(QDir::toNativeSeparators(root));
    location->setTextFormat(Qt::PlainText);
    location->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    location->setToolTip(location->text());
    layout->addWidget(location, 0, 0, 1, 4);
    auto *filters = new QWidget;
    auto *fields = new QGridLayout(filters);
    fields->setContentsMargins(0, 0, 0, 0);
    layout->addWidget(filters, 1, 0, 1, 4);
    auto *mask = new QLineEdit(session.mask);
    mask->setPlaceholderText(QStringLiteral("Name fragment or wildcard (e.g. zip or *.zip)"));
    auto *text = new QLineEdit(session.text);
    text->setPlaceholderText(QStringLiteral("Optional UTF-8 text"));
    auto *caseSensitive = new QCheckBox(QStringLiteral("Case sensitive"));
    fields->addWidget(new QLabel(QStringLiteral("File name")), 1, 0);
    fields->addWidget(mask, 1, 1, 1, 2);
    auto *type = new QComboBox;
    type->setAccessibleName(QStringLiteral("Search type"));
    type->addItems({QStringLiteral("All"), QStringLiteral("Folders only"), QStringLiteral("Files only")});
    type->setToolTip(QStringLiteral("Text and byte limits apply to files only."));
    fields->addWidget(type, 1, 3);
    auto *contains = new QCheckBox(QStringLiteral("Contains"));
    fields->addWidget(contains, 2, 0);
    text->setEnabled(false);
    caseSensitive->setEnabled(false);
    QObject::connect(contains, &QCheckBox::toggled, text, &QWidget::setEnabled);
    QObject::connect(contains, &QCheckBox::toggled, caseSensitive, &QWidget::setEnabled);
    fields->addWidget(text, 2, 1, 1, 2);
    fields->addWidget(caseSensitive, 2, 3);
    QLineEdit *sizes[2];
    QCheckBox *dates[2];
    QDateEdit *values[2];
    for (int i = 0; i < 2; ++i) {
        sizes[i] = new QLineEdit;
        sizes[i]->setValidator(new QRegularExpressionValidator(QRegularExpression(QStringLiteral("[0-9]{0,19}")), sizes[i]));
        fields->addWidget(new QLabel(i ? QStringLiteral("Max bytes") : QStringLiteral("Min bytes")), 3, i * 2);
        fields->addWidget(sizes[i], 3, i * 2 + 1);
        dates[i] = new QCheckBox(i ? QStringLiteral("Through") : QStringLiteral("Modified from"));
        values[i] = new QDateEdit(QDate::currentDate());
        values[i]->setDisplayFormat(QStringLiteral("yyyy-MM-dd"));
        values[i]->setCalendarPopup(true);
        values[i]->setEnabled(false);
        QObject::connect(dates[i], &QCheckBox::toggled, values[i], &QWidget::setEnabled);
        fields->addWidget(dates[i], 4, i * 2);
        fields->addWidget(values[i], 4, i * 2 + 1);
    }
    QObject::connect(type, &QComboBox::currentIndexChanged, &dialog, [&](int index) {
        const bool files = SearchType(index) != SearchType::Folders;
        contains->setEnabled(files);
        text->setEnabled(files && contains->isChecked());
        caseSensitive->setEnabled(files && contains->isChecked());
        for (auto *size : sizes)
            size->setEnabled(files);
    });
    auto *tabs = new QTabWidget;
    const auto makeList = [&] {
        auto *list = new QTreeWidget;
        list->setRootIsDecorated(false);
        list->setUniformRowHeights(true);
        list->setHeaderLabels({QStringLiteral("Filename"), QStringLiteral("Path")});
        list->setColumnWidth(0, 190);
        list->setTextElideMode(Qt::ElideMiddle);
        list->setSortingEnabled(true);
        list->sortByColumn(0, Qt::AscendingOrder);
        QObject::connect(list, &QTreeWidget::itemActivated, &dialog, &QDialog::accept);
        return list;
    };
    const auto populate = [](QTreeWidget *list, const QList<QFileInfo> &matches, const DetailsByPath &details) {
        list->clear();
        list->setSortingEnabled(false);
        for (const auto &item : matches) {
            const auto known = details.constFind(item.absoluteFilePath());
            const bool folder = known != details.cend() ? known->folder : item.isDir();
            const auto label = folder ? QStringLiteral("[%1]").arg(item.fileName()) : item.fileName();
            auto *row = new QTreeWidgetItem(list, {label, QDir::toNativeSeparators(item.absolutePath())});
            row->setData(0, Qt::UserRole, item.absoluteFilePath());
            row->setToolTip(1, row->text(1));
        }
        list->setSortingEnabled(true);
        if (!matches.isEmpty())
            list->setCurrentItem(list->topLevelItem(0));
    };
    auto *list = makeList();
    tabs->addTab(list, QStringLiteral("Results"));
    QTreeWidget *previous = nullptr;
    QList<QFileInfo> previousMatches;
    DetailsByPath previousDetails;
    const auto rememberResults = [&] {
        if (session.matches.isEmpty())
            return;
        if (!previous) {
            previous = makeList();
            tabs->addTab(previous, QStringLiteral("Previous Results"));
        }
        previousMatches = session.matches;
        previousDetails = session.details;
        populate(previous, previousMatches, previousDetails);
    };
    rememberResults();
    auto *bar = new QProgressBar;
    bar->hide();
    layout->addWidget(bar, 4, 0, 1, 4);
    auto *status = new QLabel(QStringLiteral("Includes subfolders. Linked entries are skipped."));
    auto *timer = new QTimer(&dialog);
    std::shared_ptr<SearchProgress> progress;
    QList<QFileInfo> matches;
    DetailsByPath details;
    bool contentSearch = false;
    const auto refresh = [&] {
        if (!contentSearch) {
            status->setText(QStringLiteral("Items checked: %1").arg(progress->processed.load()));
            return;
        }
        if (progress->counting) {
            status->setText(QStringLiteral("Counting files... %1 found").arg(progress->found.load()));
            return;
        }
        const int total = progress->found;
        bar->setRange(0, qMax(1, total));
        bar->setValue(total ? progress->processed.load() : 1);
        bar->setFormat(QStringLiteral("Files processed: %1 / %2").arg(progress->processed.load()).arg(total));
        status->setText(QStringLiteral("Checking files..."));
    };
    QObject::connect(timer, &QTimer::timeout, &dialog, refresh);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto *start = buttons->addButton(QStringLiteral("Search"), QDialogButtonBox::ActionRole);
    auto *feed = buttons->addButton(QStringLiteral("Files to listbox"), QDialogButtonBox::ActionRole);
    feed->setEnabled(false);
    auto *go = buttons->addButton(QStringLiteral("Go to file"), QDialogButtonBox::ActionRole);
    go->setEnabled(false);
    start->setDefault(true);
    layout->addWidget(tabs, 5, 0, 1, 4);
    layout->addWidget(status, 6, 0, 1, 4);
    layout->addWidget(buttons, 7, 0, 1, 4);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    constexpr int feedResult = 2;
    QObject::connect(feed, &QPushButton::clicked, &dialog, [&] { dialog.done(feedResult); });
    QObject::connect(go, &QPushButton::clicked, &dialog, &QDialog::accept);
    const auto activeList = [&] { return tabs->currentIndex() == 0 ? list : previous; };
    const auto updateButtons = [&] {
        const bool available = activeList()->currentItem() != nullptr;
        go->setEnabled(available);
        feed->setEnabled(available);
        status->setVisible(tabs->currentIndex() == 0);
        bar->setVisible(tabs->currentIndex() == 0 && contentSearch);
    };
    QObject::connect(tabs, &QTabWidget::currentChanged, &dialog, updateButtons);
    QPointer<QFutureWatcher<Results>> worker;
    QObject::connect(start, &QPushButton::clicked, &dialog, [&] {
        if (worker) {
            timer->stop();
            contentSearch = false;
            bar->hide();
            worker->cancel();
            status->setText(QStringLiteral("Search canceled."));
            start->setEnabled(false);
            return;
        }
        bool okMin = true, okMax = true;
        auto searchType = SearchType(type->currentIndex());
        const bool files = searchType != SearchType::Folders;
        const auto content = files && contains->isChecked() ? text->text() : QString();
        const bool hasMin = files && !sizes[0]->text().isEmpty();
        const bool hasMax = files && !sizes[1]->text().isEmpty();
        if (!content.isEmpty() || hasMin || hasMax)
            searchType = SearchType::Files;
        Criteria filter{filenamePattern(mask->text()),
                        content,
                        caseSensitive->isChecked() ? Qt::CaseSensitive : Qt::CaseInsensitive,
                        hasMin ? sizes[0]->text().toLongLong(&okMin) : 0,
                        hasMax ? sizes[1]->text().toLongLong(&okMax) : std::numeric_limits<qint64>::max(),
                        dates[0]->isChecked() ? values[0]->date() : QDate(),
                        dates[1]->isChecked() ? values[1]->date() : QDate(),
                        searchType};
        if (!okMin || !okMax || filter.minimum > filter.maximum || !filter.name.isValid()
            || (filter.through.isValid() && filter.from > filter.through)) {
            status->setText(QStringLiteral("Check the file mask, size and date ranges."));
            return;
        }
        session.mask = mask->text();
        session.text = text->text();
        if (!matches.isEmpty())
            rememberResults();
        tabs->setCurrentIndex(0);
        tabs->tabBar()->setEnabled(false);
        list->clear();
        matches.clear();
        feed->setEnabled(false);
        go->setEnabled(false);
        start->setText(QStringLiteral("Stop"));
        progress = std::make_shared<SearchProgress>();
        bar->setRange(0, 0);
        contentSearch = !filter.text.isEmpty();
        bar->setVisible(contentSearch);
        refresh();
        timer->start(100);
        filters->setEnabled(false);
        worker = startTask<Results>(&dialog, {}, [root, filter, progress](const auto &stop) {
            return search(root, filter, *progress, stop);
        }, [&](const Results &results) {
            refresh();
            matches = results.files;
            details = results.details;
            if (!matches.isEmpty()) {
                session.matches = matches;
                session.details = details;
            }
            populate(list, matches, details);
            const auto summary = QStringLiteral("Items found: %1    Unreadable entries: %2")
                                     .arg(matches.size()).arg(results.unreadable);
            status->setText(!contentSearch ? status->text() + QStringLiteral("    ") + summary : summary);
            if (!matches.isEmpty()) {
                list->setFocus();
                go->setEnabled(true);
                feed->setEnabled(true);
            }
        }, {}, [&] {
            timer->stop();
            worker.clear();
            tabs->tabBar()->setEnabled(true);
            start->setEnabled(true);
            start->setText(QStringLiteral("Search"));
            filters->setEnabled(true);
        });
    });
    mask->selectAll();
    const int result = dialog.exec();
    if (worker)
        worker->cancel();
    if (result == feedResult)
        panel->showResults(tabs->currentIndex() == 0 ? matches : previousMatches,
                           tabs->currentIndex() == 0 ? details : previousDetails);
    else if (result == QDialog::Accepted && activeList()->currentItem())
        panel->revealFile(QFileInfo(activeList()->currentItem()->data(0, Qt::UserRole).toString()));
}
