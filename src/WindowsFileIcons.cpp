#include "WindowsFileIcons.h"

#include <QAbstractFileIconProvider>
#include <QApplication>
#include <QDir>
#include <QStyle>
#include <QTimer>
#include <QTreeView>
#include <QtConcurrentRun>
#include <qt_windows.h>
#include <shellapi.h>

namespace {

// QFileSystemModel gathers both icons and type descriptions before directoryLoaded.
// The pane supplies its own Ext column and never displays shell type descriptions.
class GenericIcons final : public QAbstractFileIconProvider
{
public:
    QIcon icon(const QFileInfo &file) const override { return file.isDir() ? folder_ : file_; }
    QString type(const QFileInfo &file) const override
    {
        return file.isDir() ? QStringLiteral("Folder") : QStringLiteral("File");
    }

private:
    const QIcon folder_ = QApplication::style()->standardIcon(QStyle::SP_DirIcon);
    const QIcon file_ = QApplication::style()->standardIcon(QStyle::SP_FileIcon);
};

QImage shellIcon(const QString &path)
{
    const HRESULT initialized = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    SHFILEINFOW info{};
    QImage image;
    const auto native = QDir::toNativeSeparators(path);
    if (SHGetFileInfoW(reinterpret_cast<LPCWSTR>(native.utf16()), 0, &info, sizeof(info),
                       SHGFI_ICON | SHGFI_SMALLICON) && info.hIcon) {
        image = QImage::fromHICON(info.hIcon);
        DestroyIcon(info.hIcon);
    }
    if (SUCCEEDED(initialized))
        CoUninitialize();
    return image;
}

}

void useGenericIcons(QFileSystemModel *model)
{
    // The gatherer borrows its provider and can outlive the model.
    static GenericIcons provider;
    model->setIconProvider(&provider);
}

WindowsFileIcons::WindowsFileIcons(QTreeView *view) : view_(view)
{
    QObject::connect(&worker_, &QFutureWatcher<QImage>::finished, &worker_, [this] {
        if (current_.isValid() && current_.data(QFileSystemModel::FilePathRole).toString() == path_) {
            // Cache failed lookups too, so painting cannot repeatedly retry a broken icon.
            const auto image = worker_.result();
            auto *icon = new QIcon;
            if (!image.isNull())
                icon->addPixmap(QPixmap::fromImage(image));
            icons_.insert(path_, icon);
            view_->update(current_);
        }
        loadNext();
    });
}

void WindowsFileIcons::reset()
{
    pending_.clear();
    icons_.clear();
    // Let the outstanding shell call finish without applying its result to the new listing.
    current_ = QModelIndex();
}

QIcon WindowsFileIcons::icon(const QModelIndex &index)
{
    const auto path = index.data(QFileSystemModel::FilePathRole).toString();
    if (auto *cached = icons_.object(path))
        return *cached;
    if (current_ != index && !pending_.contains(index)) {
        pending_.enqueue(index);
        if (!busy_) {
            busy_ = true;
            QTimer::singleShot(0, &worker_, [this] { loadNext(); });
        }
    }
    return {};
}

void WindowsFileIcons::loadNext()
{
    while (!pending_.isEmpty()) {
        current_ = pending_.dequeue();
        if (!current_.isValid() || !view_->viewport()->rect().intersects(view_->visualRect(current_)))
            continue;
        path_ = current_.data(QFileSystemModel::FilePathRole).toString();
        worker_.setFuture(QtConcurrent::run(shellIcon, path_));
        return;
    }
    current_ = QModelIndex();
    busy_ = false;
}
