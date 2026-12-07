#include "projecttransfer.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>

namespace MusEProjectTransfer {

namespace {

QString pathKey(const QString& path)
{
    const QString canonicalPath = QFileInfo(path).canonicalFilePath();
    return canonicalPath.isEmpty() ? QDir::cleanPath(path) : canonicalPath;
}

QString availableAudioFileName(const QString& sourceName, QSet<QString>& usedNames)
{
    const QFileInfo info(sourceName);
    const QString originalName = info.fileName();
    QString candidate = originalName;
    int suffix = 2;
    while (usedNames.contains(candidate.toCaseFolded())) {
        const QString extension = info.suffix().isEmpty()
            ? QString()
            : QStringLiteral(".") + info.suffix();
        candidate = info.completeBaseName() + QStringLiteral("_") + QString::number(suffix++) + extension;
    }
    usedNames.insert(candidate.toCaseFolded());
    return candidate;
}

void removeCopiedFiles(const QStringList& copiedFiles, const QString& projectFile,
                       const QString& audioDirectory, bool audioDirectoryCreated)
{
    for (const QString& path : copiedFiles)
        QFile::remove(path);
    if (QFileInfo::exists(projectFile))
        QFile::remove(projectFile);
    if (audioDirectoryCreated)
        QDir().rmdir(audioDirectory);
}

}

bool transfer(const QString& sourceProjectFile, const QString& destinationDirectory,
              const QStringList& sourceAudioFiles, const QStringList& additionalSourceFilesToRemove,
              bool moveOriginals,
              const ProjectWriter& writeProject, Result& result, QString& error)
{
    result = {};
    error.clear();

    const QFileInfo sourceProjectInfo(sourceProjectFile);
    if (!sourceProjectInfo.exists() || !sourceProjectInfo.isFile()) {
        error = QStringLiteral("The source project file does not exist.");
        return false;
    }

    const QFileInfo destinationInfo(destinationDirectory);
    if (!destinationInfo.exists() || !destinationInfo.isDir()) {
        error = QStringLiteral("The destination folder does not exist.");
        return false;
    }

    if (!writeProject) {
        error = QStringLiteral("No project writer was provided.");
        return false;
    }

    const QString destinationRoot = destinationInfo.canonicalFilePath();
    const QString projectFilePath = QDir(destinationRoot).filePath(sourceProjectInfo.fileName());
    if (QFileInfo(projectFilePath).absoluteFilePath() == sourceProjectInfo.absoluteFilePath() ||
        QFileInfo::exists(projectFilePath)) {
        error = QStringLiteral("The destination project file already exists or is the source file.");
        return false;
    }

    QStringList uniqueAudioSources;
    QSet<QString> sourceKeys;
    for (const QString& sourcePath : sourceAudioFiles) {
        const QFileInfo audioInfo(sourcePath);
        if (!audioInfo.exists() || !audioInfo.isFile()) {
            error = QStringLiteral("A linked audio file does not exist: %1").arg(sourcePath);
            return false;
        }
        const QString key = pathKey(sourcePath);
        if (!sourceKeys.contains(key)) {
            sourceKeys.insert(key);
            uniqueAudioSources.append(audioInfo.absoluteFilePath());
        }
    }

    const QString audioDirectory = QDir(destinationRoot).filePath(QStringLiteral("audio"));
    if (!uniqueAudioSources.isEmpty() && QFileInfo::exists(audioDirectory)) {
        error = QStringLiteral("The destination already contains an audio folder.");
        return false;
    }

    QStringList audioFilePaths;
    QSet<QString> usedNames;
    for (const QString& sourcePath : uniqueAudioSources) {
        const QString name = availableAudioFileName(sourcePath, usedNames);
        audioFilePaths.append(QDir(audioDirectory).filePath(name));
    }

    bool audioDirectoryCreated = false;
    if (!uniqueAudioSources.isEmpty()) {
        if (!QDir().mkpath(audioDirectory)) {
            error = QStringLiteral("Could not create the destination audio folder.");
            return false;
        }
        audioDirectoryCreated = true;
    }

    QStringList copiedAudioFiles;
    for (qsizetype index = 0; index < uniqueAudioSources.size(); ++index) {
        if (!QFile::copy(uniqueAudioSources.at(index), audioFilePaths.at(index))) {
            error = QStringLiteral("Could not copy the linked audio file: %1").arg(uniqueAudioSources.at(index));
            removeCopiedFiles(copiedAudioFiles, projectFilePath, audioDirectory, audioDirectoryCreated);
            return false;
        }
        copiedAudioFiles.append(audioFilePaths.at(index));
    }

    if (!writeProject(projectFilePath, audioFilePaths, error)) {
        if (error.isEmpty())
            error = QStringLiteral("Could not write the destination project file.");
        removeCopiedFiles(copiedAudioFiles, projectFilePath, audioDirectory, audioDirectoryCreated);
        return false;
    }
    if (!QFileInfo::exists(projectFilePath)) {
        error = QStringLiteral("The project writer did not create the destination project file.");
        removeCopiedFiles(copiedAudioFiles, projectFilePath, audioDirectory, audioDirectoryCreated);
        return false;
    }

    result.projectFilePath = projectFilePath;
    result.audioFilePaths = audioFilePaths;
    if (moveOriginals) {
        QSet<QString> pathsToRemove;
        for (const QString& sourcePath : uniqueAudioSources)
            pathsToRemove.insert(QFileInfo(sourcePath).absoluteFilePath());
        for (const QString& sourcePath : additionalSourceFilesToRemove)
            pathsToRemove.insert(QFileInfo(sourcePath).absoluteFilePath());
        pathsToRemove.insert(sourceProjectInfo.absoluteFilePath());
        for (const QString& sourcePath : pathsToRemove) {
            if (QFileInfo::exists(sourcePath) && !QFile::remove(sourcePath))
                result.failedRemovalPaths.append(sourcePath);
        }
    }
    return true;
}

}