#pragma once

#include "SpaceTree.h"
#include <QDialog>
#include <QFileInfo>
#include <QSet>

class SpaceMap;

class SpaceAnalyzer final : public QDialog
{
    Q_OBJECT
public:
    explicit SpaceAnalyzer(const QString &directory, QWidget *parent,
                           SpaceTree::Now now = std::chrono::steady_clock::now);
    void markRemoved(const QSet<QString> &paths);

signals:
    void revealRequested(const QFileInfo &item);
    void removeRequested(const QList<QFileInfo> &items, bool permanently);

private:
    SpaceMap *map_;
};
