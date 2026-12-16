#include "ZipBrowser.h"

#include "FileNames.h"
#include "FilePanel.h"
#include "FileSize.h"
#include "FileTransfer.h"
#include "OperationQueue.h"

#include <QApplication>
#include <QDialogButtonBox>
#include <QDir>
#include <QHeaderView>
#include <QFile>
#include <QEventLoop>
#include <QLabel>
#include <QMessageBox>
#include <QProcess>
#include <QProgressDialog>
#include <QPushButton>
#include <QTemporaryDir>
#include <QTreeWidget>
#include <QVBoxLayout>

bool safeArchivePath(const QString &path)
{
    if (path.contains(u'\\') || path.contains(u':') || path.count(u'/') > 128)
        return false;
    for (const auto &part : path.split(u'/'))
        if (!validName(part))
            return false;
    return true;
}

namespace {

bool readZip(QWidget *owner, const QStringList &arguments, const QByteArray &selection, QByteArray &output)
{
    QProcess process;
    QProgressDialog progress(selection.isEmpty() ? QStringLiteral("Reading archive directory...")
                                                 : QStringLiteral("Extracting selected files..."),
                             QStringLiteral("Cancel"), 0, 0, owner);
    progress.setMinimumDuration(0);
    progress.setWindowModality(Qt::WindowModal);
    QEventLoop loop;
    QObject::connect(&progress, &QProgressDialog::canceled, &process, &QProcess::kill);
    QObject::connect(&process, &QProcess::finished, &loop, &QEventLoop::quit);
    QObject::connect(&process, &QProcess::errorOccurred, &loop, [&](auto error) {
        if (error == QProcess::FailedToStart)
            loop.quit();
    });
    process.start(QCoreApplication::applicationDirPath() + QStringLiteral("/ZipReader.exe"), arguments);
    if (process.state() != QProcess::NotRunning) {
        process.write(selection);
        process.closeWriteChannel();
        progress.show();
        if (process.state() != QProcess::NotRunning)
            loop.exec();
    }
    const bool canceled = progress.wasCanceled();
    progress.hide();
    if (canceled)
        return false;
    if (process.error() == QProcess::FailedToStart || process.exitStatus() != QProcess::NormalExit || process.exitCode()) {
        const auto error = QString::fromUtf8(process.readAllStandardError()).trimmed();
        QMessageBox::warning(owner, QStringLiteral("Browse ZIP"), error.isEmpty() ? process.errorString() : error);
        return false;
    }
    output = process.readAllStandardOutput();
    return true;
}

struct Member
{
    QString path;
    QByteArray record;
    QTreeWidgetItem *row;
    bool directory;
};

bool selected(QTreeWidgetItem *row)
{
    for (; row; row = row->parent())
        if (row->isSelected())
            return true;
    return false;
}

}

void browseZip(QWidget *owner, const QFileInfo &archive, const QString &destination, OperationQueue *queue)
{
    const QString zip = archive.absoluteFilePath();
    QByteArray listing;
    if (!readZip(owner, {zip}, {}, listing))
        return;
    QDialog dialog(owner);
    dialog.setWindowTitle(QStringLiteral("Browse ZIP - %1").arg(archive.fileName()));
    dialog.resize(680, 460);
    auto *layout = new QVBoxLayout(&dialog);
    auto *tree = new QTreeWidget;
    tree->setHeaderLabels({QStringLiteral("Name"), QStringLiteral("Unpacked bytes")});
    tree->setSelectionMode(QAbstractItemView::ExtendedSelection);
    tree->header()->setStretchLastSection(false);
    tree->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    tree->header()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    layout->addWidget(tree);
    QHash<QString, QTreeWidgetItem *> nodes;
    QList<Member> members;
    int skipped = 0;
    for (const auto &line : listing.split('\n')) {
        const auto record = line.trimmed();
        if (record.isEmpty())
            continue;
        const auto fields = record.split('\t');
        if (fields.size() != 3 || fields[0] != QByteArray::number(fields[0].toInt())) {
            ++skipped;
            continue;
        }
        QString path = QString::fromUtf8(QByteArray::fromBase64(fields[2]));
        const bool folder = path.endsWith(u'/');
        if (folder)
            path.chop(1);
        if (!safeArchivePath(path)) {
            ++skipped;
            continue;
        }
        auto *node = tree->invisibleRootItem();
        QString prefix;
        for (const auto &part : path.split(u'/')) {
            prefix += u'/' + part;
            auto *&child = nodes[prefix];
            if (!child)
                child = new QTreeWidgetItem(node, {part});
            node = child;
        }
        if (!folder)
            node->setText(1, formatByteCount(fields[1].toLongLong()));
        members.append({path, record, node, folder});
    }
    auto *summary = new QLabel(QStringLiteral("Entries: %1    Unsafe or unsupported names skipped: %2")
                                   .arg(members.size()).arg(skipped));
    layout->addWidget(summary);
    auto *pathLabel = new QLabel(QStringLiteral("Extract to: %1").arg(QDir::toNativeSeparators(destination)));
    pathLabel->setTextFormat(Qt::PlainText);
    pathLabel->setWordWrap(true);
    layout->addWidget(pathLabel);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    auto *extract = buttons->addButton(QStringLiteral("Extract selected"), QDialogButtonBox::ActionRole);
    auto *all = buttons->addButton(QStringLiteral("Extract all"), QDialogButtonBox::ActionRole);
    all->setEnabled(!members.isEmpty() && !destination.isEmpty());
    extract->setEnabled(false);
    layout->addWidget(buttons);
    bool everything = false;
    QObject::connect(tree, &QTreeWidget::itemSelectionChanged, &dialog, [&] {
        extract->setEnabled(!destination.isEmpty() && !tree->selectedItems().isEmpty());
    });
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    QObject::connect(extract, &QPushButton::clicked, &dialog, &QDialog::accept);
    QObject::connect(all, &QPushButton::clicked, &dialog, [&] { everything = true; dialog.accept(); });
    if (dialog.exec() != QDialog::Accepted)
        return;

    auto stage = std::make_shared<QTemporaryDir>();
    QDir root(stage->path());
    if (!stage->isValid() || !root.mkdir("files") || !root.mkdir("tree")) {
        QMessageBox::warning(owner, QStringLiteral("Extract"), QStringLiteral("Cannot create temporary storage."));
        return;
    }
    QDir treeRoot(root.filePath("tree"));
    QByteArray request;
    QList<Member> files;
    for (const auto &member : members) {
        if (!everything && !selected(member.row))
            continue;
        const auto parent = member.directory ? member.path : member.path.left(qMax<qsizetype>(0, member.path.lastIndexOf(u'/')));
        if (!parent.isEmpty() && !treeRoot.mkpath(parent)) {
            QMessageBox::warning(owner, QStringLiteral("Extract"), QStringLiteral("Cannot create %1").arg(parent));
            return;
        }
        if (!member.directory) {
            files.append(member);
            request += member.record + '\n';
        }
    }
    if (!request.isEmpty() && !readZip(owner, {zip, root.filePath("files")}, request, listing))
        return;
    for (const auto &file : files) {
        const QString index = QString::fromLatin1(file.record.split('\t').first());
        if (!QFile::rename(root.filePath("files/" + index), treeRoot.filePath(file.path))) {
            QMessageBox::warning(owner, QStringLiteral("Extract"),
                                 QStringLiteral("Duplicate or unusable archive path: %1").arg(file.path));
            return;
        }
    }
    const auto items = treeRoot.entryInfoList(QDir::AllEntries | QDir::Hidden | QDir::NoDotAndDotDot);
    if (items.isEmpty())
        return;
    queue->submit(false, [owner, stage, items, destination, treeRoot](auto state, auto done) {
        startFileTransfer(owner, items, treeRoot.path(), destination, {}, false,
            [owner](const FileTransferResult &result) {
                if (!result.validDestination || !result.failures.isEmpty())
                    QMessageBox::warning(owner, QStringLiteral("Extract"),
                        result.failures.isEmpty() ? QStringLiteral("Destination unavailable.") : result.failures.first());
            }, [owner, stage, done] {
                for (auto *panel : owner->findChildren<FilePanel *>())
                    panel->refreshNetworkDirectory();
                done();
            }, state);
    });
}
