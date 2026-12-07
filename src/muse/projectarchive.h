#ifndef MUSE_PROJECTARCHIVE_H
#define MUSE_PROJECTARCHIVE_H

#include <QString>

namespace MusEProjectArchive {

QString suffix();
bool create(const QString& sourceDirectory, const QString& archivePath, QString& error);

}

#endif