#ifndef MUSE_PROJECTTRANSFER_H
#define MUSE_PROJECTTRANSFER_H

#include <QString>
#include <QStringList>

#include <functional>

namespace MusEProjectTransfer {

struct Result
{
    QString projectFilePath;
    QStringList audioFilePaths;
    QStringList failedRemovalPaths;
};

using ProjectWriter = std::function<bool(const QString& projectFilePath,
                                         const QStringList& audioFilePaths,
                                         QString& error)>;

bool transfer(const QString& sourceProjectFile, const QString& destinationDirectory,
              const QStringList& sourceAudioFiles, const QStringList& additionalSourceFilesToRemove,
              bool moveOriginals,
              const ProjectWriter& writeProject, Result& result, QString& error);

}

#endif