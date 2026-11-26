#include "contentseed.h"

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>

/**
 * @details The only place a Linux install's bundled content reaches the user's documents.
 * A copy is made writable for its owner: package files are often read-only, and QFile::copy()
 * keeps the source permissions, which would leave e.g. "My brushes.mbrush" impossible to save.
 */
int SeedBundledContent(const QString &bundled_dir, const QString &user_dir, const QString &version)
{
    const QDir source(bundled_dir);
    if(!source.exists())
        return 0;
    QFile marker(user_dir + "/.content-version");
    if(marker.open(QIODevice::ReadOnly) && marker.readAll().trimmed() == version.toUtf8())
        return 0;
    marker.close();

    int copied = 0;
    QDirIterator it(bundled_dir, QDir::Files, QDirIterator::Subdirectories);
    while(it.hasNext()){
        const QString from = it.next();
        if(it.fileName() == ".gitkeep")
            continue;
        const QString to = user_dir + "/" + source.relativeFilePath(from);
        if(QFile::exists(to)){
            if(QFileInfo(from).suffix().compare("txt", Qt::CaseInsensitive) != 0)
                continue; // the user's own copy wins
            QFile::remove(to);
        }
        QDir().mkpath(QFileInfo(to).path());
        if(QFile::copy(from, to)){
            QFile::setPermissions(to, QFile::permissions(to) | QFileDevice::WriteOwner);
            copied++;
        }
    }
    if(marker.open(QIODevice::WriteOnly | QIODevice::Truncate))
        marker.write(version.toUtf8());
    return copied;
}
