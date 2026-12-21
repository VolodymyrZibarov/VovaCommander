#include "QuickView.h"
#include "AppFonts.h"

#include "DirectoryScan.h"
#include "FileSize.h"
#include "NetworkTask.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFutureWatcher>
#include <QLabel>
#include <QLocale>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QPromise>
#include <QStringConverter>
#include <QTextBlock>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>
#include <limits>

namespace {

QString filePreview(const QString &path)
{
    constexpr qint64 previewLimit = 64 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QStringLiteral("Could not read the file. %1").arg(file.errorString());

    const QByteArray bytes = file.read(previewLimit);
    if (file.error() != QFile::NoError)
        return QStringLiteral("Could not read the file. %1").arg(file.errorString());

    if (bytes.isEmpty())
        return QStringLiteral("Empty file");

    const QMimeDatabase database;
    const auto mime = database.mimeTypeForData(bytes);
    const auto encoding = QStringConverter::encodingForData(bytes);
    if (!encoding && !mime.isDefault() && !mime.inherits(QStringLiteral("text/plain"))
        && mime.name() != QStringLiteral("application/json")
        && mime.name() != QStringLiteral("application/xml")) {
        return QStringLiteral("<binary content>");
    }

    QStringDecoder decoder(encoding.value_or(QStringConverter::Utf8));
    QString text = decoder(bytes);
    if (decoder.hasError() && !encoding && !mime.isDefault()) {
        QStringDecoder localDecoder(QStringConverter::System);
        text = localDecoder(bytes);
        if (localDecoder.hasError())
            return QStringLiteral("<binary content>");
    } else if (decoder.hasError()) {
        return QStringLiteral("<binary content>");
    }

    if (std::any_of(text.cbegin(), text.cend(), [](QChar c) {
        return c.category() == QChar::Other_Control && c != u'\r' && c != u'\n' && c != u'\t' && c != u'\f';
    })) {
        return QStringLiteral("<binary content>");
    }
    if (!file.atEnd())
        text.append(QStringLiteral("\n\n[Preview limited to the first 64 KiB.]"));
    return text;
}

QString folderSummary(const DirectoryStats &stats, bool counting, const QStringList &unreadable = {})
{
    const QLocale locale;
    QString result = QStringLiteral("Subfolders: %1\nFiles: %2\nTotal size: %3")
                         .arg(locale.toString(stats.folders), locale.toString(stats.files),
                              formatByteCount(stats.bytes));
    if (counting)
        result.append(QStringLiteral("\n\nCounting folder contents…"));
    if (!unreadable.isEmpty()) {
        result.append(QStringLiteral("\n\nUnreadable folders (%1)\n").arg(unreadable.size()));
        result.append(unreadable.join(u'\n'));
    }
    return result;
}

QString folderPreview(const QFileInfo &item, QPromise<QString> &promise)
{
    const QString path = item.absoluteFilePath();
    promise.setProgressRange(0, std::numeric_limits<int>::max());
    int update = 0;
    QStringList unreadable;
    const auto stats = scanDirectory(path, [&promise] { return promise.isCanceled(); }, ScanLinks::Skip,
                                     [&](const DirectoryStats &partial) {
        promise.setProgressValueAndText(++update, folderSummary(partial, true, unreadable));
    }, [&](const QString &folder) {
        unreadable.append(QDir::toNativeSeparators(folder));
    });
    return folderSummary(stats, false, unreadable);
}

}

QuickView::QuickView(QWidget *parent)
    : QWidget(parent), path_(new QLabel(this)), content_(new QPlainTextEdit(this))
{
    path_->setTextFormat(Qt::PlainText);
    path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    content_->setAccessibleName(QStringLiteral("Quick View content"));
    content_->setReadOnly(true);
    content_->setFont(AppFonts::preview());
    content_->installEventFilter(this);
    connect(content_, &QPlainTextEdit::textChanged, this, &QuickView::colorFolderSize);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(2, 2, 2, 2);
    layout->setSpacing(2);
    layout->addWidget(path_);
    layout->addWidget(content_, 1);
}

bool QuickView::eventFilter(QObject *object, QEvent *event)
{
    if (object == content_ && event->type() == QEvent::PaletteChange)
        colorFolderSize();
    return QWidget::eventFilter(object, event);
}

void QuickView::colorFolderSize()
{
    QList<QTextEdit::ExtraSelection> selections;
    if (folder_) {
        const auto block = content_->document()->findBlockByNumber(2);
        if (block.isValid()) {
            for (const auto &range : byteFormats(block.text(), content_->palette().color(QPalette::Base))) {
                QTextCursor cursor(block);
                cursor.setPosition(block.position() + range.start);
                cursor.movePosition(QTextCursor::Right, QTextCursor::KeepAnchor, range.length);
                selections.append({cursor, range.format});
            }
        }
    }
    content_->setExtraSelections(selections);
}

QuickView::~QuickView()
{
    cancel();
}

void QuickView::cancel()
{
    if (pending_) {
        pending_->cancel();
        pending_->deleteLater();
        pending_ = nullptr;
    }
    currentPath_.clear();
}

void QuickView::showItem(const QFileInfo &item)
{
    const QString path = item.filePath().isEmpty() ? QString() : item.absoluteFilePath();
    if (!path.isEmpty() && path == currentPath_)
        return;

    cancel();
    currentPath_ = path;
    path_->setText(path.isEmpty() ? QStringLiteral("Quick View") : QDir::toNativeSeparators(path));
    path_->setToolTip(QDir::toNativeSeparators(path));
    const bool folder = item.isDir() || item.isJunction();
    folder_ = folder;
    content_->setLineWrapMode(folder ? QPlainTextEdit::NoWrap : QPlainTextEdit::WidgetWidth);
    if (path.isEmpty() || (!folder && !item.isFile())) {
        content_->setPlainText(QStringLiteral("Select a file or folder to preview."));
        return;
    }

    content_->setPlainText(folder ? folderSummary({}, true) : QStringLiteral("Reading file…"));
    auto *watcher = new QFutureWatcher<QString>(this);
    pending_ = watcher;
    if (isNetworkPath(path)) {
        showNetworkProgress(this, watcher, folder ? QStringLiteral("Counting network folder contents…") : QStringLiteral("Reading network file…"),
                            [this, watcher] {
            if (watcher == pending_) {
                currentPath_.clear();
                content_->setPlainText(QStringLiteral("Preview canceled."));
            }
        });
    }
    connect(watcher, &QFutureWatcherBase::progressTextChanged, this, [this, watcher](const QString &text) {
        if (watcher == pending_ && !watcher->isCanceled() && !text.isEmpty())
            content_->setPlainText(text);
    });
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this, watcher] {
        if (watcher != pending_)
            return;
        if (!watcher->isCanceled() && watcher->future().resultCount() != 0)
            content_->setPlainText(watcher->result());
        pending_ = nullptr;
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([item, folder](QPromise<QString> &promise) {
        if (promise.isCanceled())
            return;
        const QString text = folder ? folderPreview(item, promise) : filePreview(item.absoluteFilePath());
        if (!promise.isCanceled())
            promise.addResult(text);
    }));
}
