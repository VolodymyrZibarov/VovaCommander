#include "ZipReader.h"

#include <QDir>
#include <QFile>
#include <miniz.h>
#include <limits>

struct ZipReader::Reader
{
    Reader(const QString &path, std::function<bool()> cancel) : input(path), canceled(std::move(cancel)) {}
    ~Reader()
    {
        if (zip.m_pState)
            mz_zip_reader_end(&zip);
    }

    QString open()
    {
        if (!input.open(QIODevice::ReadOnly))
            return input.errorString();
        if (input.isSequential() || input.size() < 0)
            return QStringLiteral("ZIP browsing requires a seekable archive.");
        zip.m_pIO_opaque = this;
        zip.m_pRead = [](void *context, mz_uint64 offset, void *buffer, size_t count) -> size_t {
            auto &reader = *static_cast<Reader *>(context);
            if (reader.canceled() || offset > reader.zip.m_archive_size
                || count > reader.zip.m_archive_size - offset || !reader.input.seek(offset))
                return 0;
            const auto read = reader.input.read(static_cast<char *>(buffer), count);
            return read < 0 ? 0 : size_t(read);
        };
        if (!mz_zip_reader_init(&zip, input.size(), MZ_ZIP_FLAG_DO_NOT_SORT_CENTRAL_DIRECTORY))
            return error();
        return {};
    }

    QString error() const
    {
        return QString::fromLatin1(mz_zip_get_error_string(zip.m_last_error));
    }

    bool member(quint32 index, ZipMember &entry)
    {
        mz_zip_archive_file_stat stat;
        if (!mz_zip_reader_file_stat(&zip, index, &stat)
            || stat.m_uncomp_size > mz_uint64(std::numeric_limits<qint64>::max()))
            return false;
        // The fixed-size name in file_stat can be truncated.
        const auto length = mz_zip_reader_get_filename(&zip, index, nullptr, 0);
        QByteArray name(length, Qt::Uninitialized);
        if (!length || mz_zip_reader_get_filename(&zip, index, name.data(), length) != length)
            return false;
        name.chop(1);
        entry = {QString::fromUtf8(name), bool(stat.m_is_directory), qint64(stat.m_uncomp_size),
                 index, stat.m_crc32};
        if (entry.directory && entry.path.endsWith(u'/'))
            entry.path.chop(1);
        return true;
    }

    QFile input;
    std::function<bool()> canceled;
    mz_zip_archive zip{};
};

namespace {

struct Output {
    QFile &file;
    qint64 size;
    const std::function<bool()> &canceled;
    const std::function<void(qint64)> &progress;
};

size_t writeBlock(void *context, mz_uint64 offset, const void *data, size_t count)
{
    auto &out = *static_cast<Output *>(context);
    if (out.canceled() || offset != mz_uint64(out.file.pos()) || offset > mz_uint64(out.size)
        || count > mz_uint64(out.size) - offset)
        return 0;
    if (out.file.write(static_cast<const char *>(data), count) != qint64(count))
        return 0;
    if (out.progress)
        out.progress(out.file.pos());
    return count;
}

}

ZipReader::ZipReader(const QString &path, std::function<bool()> canceled)
    : reader_(std::make_unique<Reader>(path, std::move(canceled)))
{
}

ZipReader::~ZipReader() = default;

QString ZipReader::open()
{
    return reader_->open();
}

QString ZipReader::list(QList<ZipMember> &members)
{
    auto &reader = *reader_;
    for (quint32 i = 0; i < mz_zip_reader_get_num_files(&reader.zip); ++i) {
        if (reader.canceled())
            return QStringLiteral("Canceled");
        ZipMember entry;
        if (!reader.member(i, entry))
            return QStringLiteral("Invalid ZIP directory entry.");
        members.append(std::move(entry));
    }
    return {};
}

QString ZipReader::extract(const ZipMember &file, const QString &outputPath,
                           const std::function<void(qint64)> &progress)
{
    auto &reader = *reader_;
    if (reader.canceled())
        return QStringLiteral("Canceled");
    ZipMember current;
    if (!reader.member(file.index, current) || current.directory || current.path != file.path
        || current.size != file.size || current.crc != file.crc)
        return QStringLiteral("The archive changed. Reopen it and try again.");
    if (!mz_zip_reader_is_file_supported(&reader.zip, file.index))
        return QStringLiteral("Encrypted or unsupported ZIP entry: %1").arg(file.path);
    QFile output(outputPath);
    if (!output.open(QIODevice::WriteOnly | QIODevice::NewOnly))
        return output.errorString();
    Output sink{output, file.size, reader.canceled, progress};
    if (!mz_zip_reader_extract_to_callback(&reader.zip, file.index, writeBlock, &sink, 0))
        return output.error() == QFileDevice::NoError ? reader.error() : output.errorString();
    if (!output.flush())
        return output.errorString();
    if (output.pos() != file.size)
        return QStringLiteral("Incorrect extracted size for %1").arg(file.path);
    return {};
}

QString listZip(const QString &path, QList<ZipMember> &members, const std::atomic_bool &cancel)
{
    ZipReader reader(path, [&] { return cancel.load(); });
    if (const auto error = reader.open(); !error.isEmpty())
        return error;
    return reader.list(members);
}

QString extractZip(const QString &path, const QList<ZipMember> &files, const QString &stage,
                   const std::atomic_bool &cancel)
{
    ZipReader reader(path, [&] { return cancel.load(); });
    if (const auto error = reader.open(); !error.isEmpty())
        return error;
    for (const auto &file : files) {
        const QString error = reader.extract(file, QDir(stage).filePath(QString::number(file.index)));
        if (!error.isEmpty())
            return error;
    }
    return {};
}
