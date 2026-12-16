#include "FileSearch.h"

#include "FilePanel.h"
#include "NetworkTask.h"

#include <QCheckBox>
#include <QDateEdit>
#include <QDialog>
#include <QDialogButtonBox>
#include <QDir>
#include <QFile>
#include <QGridLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QPushButton>
#include <QRegularExpression>
#include <QRegularExpressionValidator>
#include <filesystem>
#include <limits>

namespace {

struct Criteria
{
    QRegularExpression name;
    QByteArray text;
    qint64 minimum;
    qint64 maximum;
    QDate from;
    QDate through;
};

struct Results
{
    QStringList paths;
    int unreadable = 0;
};

bool containsText(const QString &path, const QByteArray &text, const CancellationCheck &stop, Results &results)
{
    if (text.isEmpty())
        return true;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly)) {
        ++results.unreadable;
        return false;
    }
    QByteArray tail;
    while (!stop()) {
        const auto block = file.read(64 * 1024);
        if (file.error() != QFile::NoError) {
            ++results.unreadable;
            break;
        }
        if (block.isEmpty())
            break;
        tail += block;
        if (tail.contains(text))
            return true;
        tail = tail.right(text.size() - 1);
    }
    return false;
}

Results search(const QString &root, const Criteria &filter, const CancellationCheck &stop)
{
    Results results;
    QStringList pending{root};
    while (!pending.isEmpty() && !stop()) {
        std::error_code error;
        const auto folder = QFileInfo(pending.takeLast()).filesystemAbsoluteFilePath();
        std::filesystem::directory_iterator child(folder, error), end;
        for (; !error && child != end && !stop(); child.increment(error)) {
            const QFileInfo item(child->path());
            if (item.isSymLink() || item.isJunction())
                continue;
            if (item.isDir()) {
                pending.append(item.absoluteFilePath());
                continue;
            }
            if (!item.isFile() || !filter.name.match(item.fileName()).hasMatch()
                || item.size() < filter.minimum || item.size() > filter.maximum)
                continue;
            const auto date = item.lastModified().date();
            if ((filter.from.isValid() && date < filter.from)
                || (filter.through.isValid() && date > filter.through))
                continue;
            if (containsText(item.absoluteFilePath(), filter.text, stop, results))
                results.paths.append(QDir::toNativeSeparators(item.absoluteFilePath()));
        }
        if (error)
            ++results.unreadable;
    }
    return results;
}

}

void findFiles(FilePanel *panel)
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
    auto *mask = new QLineEdit(QStringLiteral("*"));
    auto *text = new QLineEdit;
    text->setPlaceholderText(QStringLiteral("Optional, case-sensitive UTF-8 text"));
    fields->addWidget(new QLabel(QStringLiteral("File name")), 1, 0);
    fields->addWidget(mask, 1, 1, 1, 3);
    fields->addWidget(new QLabel(QStringLiteral("Contains")), 2, 0);
    fields->addWidget(text, 2, 1, 1, 3);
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
    auto *list = new QListWidget;
    list->setUniformItemSizes(true);
    list->setHorizontalScrollBarPolicy(Qt::ScrollBarAsNeeded);
    auto *status = new QLabel(QStringLiteral("Includes subfolders. Linked entries are skipped."));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto *start = buttons->addButton(QStringLiteral("Search"), QDialogButtonBox::ActionRole);
    auto *go = buttons->addButton(QStringLiteral("Go to file"), QDialogButtonBox::ActionRole);
    go->setEnabled(false);
    start->setDefault(true);
    layout->addWidget(list, 5, 0, 1, 4);
    layout->addWidget(status, 6, 0, 1, 4);
    layout->addWidget(buttons, 7, 0, 1, 4);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(go, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(list, &QListWidget::itemActivated, &dialog, &QDialog::accept);
    QPointer<QFutureWatcher<Results>> worker;
    QObject::connect(start, &QPushButton::clicked, &dialog, [&] {
        if (worker) {
            worker->cancel();
            status->setText(QStringLiteral("Search canceled."));
            start->setEnabled(false);
            return;
        }
        bool okMin = true, okMax = true;
        Criteria filter{QRegularExpression::fromWildcard(mask->text().isEmpty() ? QStringLiteral("*") : mask->text(),
                                                        Qt::CaseInsensitive),
                        text->text().toUtf8(),
                        sizes[0]->text().isEmpty() ? 0 : sizes[0]->text().toLongLong(&okMin),
                        sizes[1]->text().isEmpty() ? std::numeric_limits<qint64>::max() : sizes[1]->text().toLongLong(&okMax),
                        dates[0]->isChecked() ? values[0]->date() : QDate(),
                        dates[1]->isChecked() ? values[1]->date() : QDate()};
        if (!okMin || !okMax || filter.minimum > filter.maximum || !filter.name.isValid()
            || (filter.through.isValid() && filter.from > filter.through)) {
            status->setText(QStringLiteral("Check the file mask, size and date ranges."));
            return;
        }
        list->clear();
        go->setEnabled(false);
        start->setText(QStringLiteral("Stop"));
        status->setText(QStringLiteral("Searching..."));
        filters->setEnabled(false);
        worker = startTask<Results>(&dialog, {}, [root, filter](const auto &stop) {
            return search(root, filter, stop);
        }, [=](const Results &results) {
            list->addItems(results.paths);
            status->setText(QStringLiteral("Files found: %1    Unreadable entries: %2")
                                .arg(results.paths.size()).arg(results.unreadable));
            if (list->count()) {
                list->setCurrentRow(0);
                list->setFocus();
                go->setEnabled(true);
            }
        }, {}, [&] {
            worker.clear();
            start->setEnabled(true);
            start->setText(QStringLiteral("Search"));
            filters->setEnabled(true);
        });
    });
    mask->selectAll();
    if (dialog.exec() == QDialog::Accepted && list->currentItem()) {
        const QFileInfo file(QDir::fromNativeSeparators(list->currentItem()->text()));
        panel->openDirectory(file.absolutePath(), file.fileName());
    }
    if (worker)
        worker->cancel();
}
