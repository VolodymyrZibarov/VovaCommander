#include "QuickView.h"

#include "DirectoryScan.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QFontDatabase>
#include <QFutureWatcher>
#include <QLabel>
#include <QLocale>
#include <QMimeDatabase>
#include <QPlainTextEdit>
#include <QPromise>
#include <QStringConverter>
#include <QVBoxLayout>
#include <QtConcurrentRun>

#include <algorithm>

namespace {

QString filePreview(const QString &path)
{
    constexpr qint64 previewLimit = 64 * 1024;
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return QObject::tr("Could not read the file. %1").arg(file.errorString());

    const QByteArray bytes = file.read(previewLimit);
    if (file.error() != QFile::NoError)
        return QObject::tr("Could not read the file. %1").arg(file.errorString());

    if (bytes.isEmpty())
        return QObject::tr("Empty file");

    const QMimeDatabase database;
    const auto mime = database.mimeTypeForData(bytes);
    const auto encoding = QStringConverter::encodingForData(bytes);
    if (!encoding && !mime.isDefault() && !mime.inherits(QStringLiteral("text/plain"))
        && mime.name() != QStringLiteral("application/json")
        && mime.name() != QStringLiteral("application/xml")) {
        return QObject::tr("<binary content>");
    }

    QStringDecoder decoder(encoding.value_or(QStringConverter::Utf8));
    QString text = decoder(bytes);
    if (decoder.hasError() && !encoding && !mime.isDefault()) {
        QStringDecoder localDecoder(QStringConverter::System);
        text = localDecoder(bytes);
        if (localDecoder.hasError())
            return QObject::tr("<binary content>");
    } else if (decoder.hasError()) {
        return QObject::tr("<binary content>");
    }

    if (std::any_of(text.cbegin(), text.cend(), [](QChar c) {
        return c.category() == QChar::Other_Control && c != u'\r' && c != u'\n' && c != u'\t' && c != u'\f';
    })) {
        return QObject::tr("<binary content>");
    }
    if (!file.atEnd())
        text.append(QObject::tr("\n\n[Preview limited to the first 64 KiB.]"));
    return text;
}

QString folderPreview(const QFileInfo &item, QPromise<QString> &promise)
{
    const QString path = item.isJunction() ? item.junctionTarget() : item.absoluteFilePath();
    const DirectoryStats stats = scanDirectory(path, [&promise] { return promise.isCanceled(); });
    const QLocale locale;
    QString result = QObject::tr("Subfolders: %1\nFiles: %2\nTotal size: %3")
                         .arg(locale.toString(stats.folders), locale.toString(stats.files),
                              locale.formattedDataSize(stats.bytes));
    if (stats.incomplete)
        result.append(QObject::tr("\nSome folders could not be read."));
    return result;
}

}

QuickView::QuickView(QWidget *parent)
    : QWidget(parent), path_(new QLabel(this)), content_(new QPlainTextEdit(this))
{
    path_->setTextFormat(Qt::PlainText);
    path_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    content_->setAccessibleName(tr("Quick View content"));
    content_->setReadOnly(true);
    content_->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(path_);
    layout->addWidget(content_, 1);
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
    path_->setText(path.isEmpty() ? tr("Quick View") : QDir::toNativeSeparators(path));
    path_->setToolTip(QDir::toNativeSeparators(path));
    const bool folder = item.isDir() || item.isJunction();
    if (path.isEmpty() || (!folder && !item.isFile())) {
        content_->setPlainText(tr("Select a file or folder to preview."));
        return;
    }

    content_->setPlainText(folder ? tr("Counting folder contents…") : tr("Reading file…"));
    auto *watcher = new QFutureWatcher<QString>(this);
    pending_ = watcher;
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
