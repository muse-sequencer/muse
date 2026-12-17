#include "projectarchive.h"

#include <QDir>
#include <QFileInfo>
#include <QProcess>

namespace MusEProjectArchive {

QString suffix()
{
#ifdef Q_OS_WIN
    return QStringLiteral(".zip");
#elif defined(Q_OS_MACOS)
    return QStringLiteral(".zip");
#else
    return QStringLiteral(".tar.gz");
#endif
}

#ifdef Q_OS_WIN
static QString powerShellLiteral(const QString& path)
{
    QString escapedPath = QDir::toNativeSeparators(path);
    escapedPath.replace("'", "''");
    return QString("'%1'").arg(escapedPath);
}
#endif

bool create(const QString& sourceDirectory, const QString& archivePath, QString& error)
{
    QProcess process;
#ifdef Q_OS_WIN
    const QString command = QString("$ErrorActionPreference='Stop'; Add-Type -AssemblyName System.IO.Compression.FileSystem; "
                                    "[System.IO.Compression.ZipFile]::CreateFromDirectory(%1, %2, "
                                    "[System.IO.Compression.CompressionLevel]::Optimal, $false)")
        .arg(powerShellLiteral(sourceDirectory), powerShellLiteral(archivePath));
    process.start(QStringLiteral("powershell"),
                  QStringList() << QStringLiteral("-NoProfile") << QStringLiteral("-NonInteractive")
                                << QStringLiteral("-Command") << command);
#elif defined(Q_OS_MACOS)
    process.start(QStringLiteral("ditto"),
                  QStringList() << QStringLiteral("-c") << QStringLiteral("-k")
                                << QStringLiteral("--sequesterRsrc") << QStringLiteral("--keepParent")
                                << sourceDirectory << archivePath);
#else
    const QFileInfo sourceInfo(sourceDirectory);
    process.start(QStringLiteral("tar"),
                  QStringList() << QStringLiteral("-czf") << archivePath
                                << QStringLiteral("-C") << sourceInfo.absolutePath()
                                << sourceInfo.fileName());
#endif
    if (!process.waitForStarted()) {
        error = process.errorString();
        return false;
    }
    if (!process.waitForFinished(-1) || process.exitStatus() != QProcess::NormalExit || process.exitCode() != 0) {
        error = process.errorString();
        const QByteArray output = process.readAllStandardError();
        if (!output.isEmpty())
            error += QStringLiteral("\n") + QString::fromLocal8Bit(output);
        return false;
    }
    return true;
}

}