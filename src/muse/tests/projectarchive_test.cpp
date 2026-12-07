#include <algorithm>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QTemporaryDir>
#include <QtTest>

#include "projectarchive.h"

class ProjectArchiveTest : public QObject
{
    Q_OBJECT

private slots:
    void suffixMatchesPlatform();
    void archiveContainsProjectAndAudioFiles();
    void missingSourceReturnsError();
};

void ProjectArchiveTest::suffixMatchesPlatform()
{
#if defined(Q_OS_WIN) || defined(Q_OS_MACOS)
    QCOMPARE(MusEProjectArchive::suffix(), QStringLiteral(".zip"));
#else
    QCOMPARE(MusEProjectArchive::suffix(), QStringLiteral(".tar.gz"));
#endif
}

void ProjectArchiveTest::archiveContainsProjectAndAudioFiles()
{
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());

    const QString sourceDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("Test Project"));
    const QString audioDirectory = QDir(sourceDirectory).filePath(QStringLiteral("audio"));
    QVERIFY(QDir().mkpath(audioDirectory));

    QFile projectFile(QDir(sourceDirectory).filePath(QStringLiteral("song.muse")));
    QVERIFY(projectFile.open(QIODevice::WriteOnly));
    QCOMPARE(projectFile.write("project data"), qint64(12));
    projectFile.close();

    QFile audioFile(QDir(audioDirectory).filePath(QStringLiteral("linked.wav")));
    QVERIFY(audioFile.open(QIODevice::WriteOnly));
    QCOMPARE(audioFile.write("audio data"), qint64(10));
    audioFile.close();

    const QString archivePath = QDir(temporaryDirectory.path()).filePath(
        QStringLiteral("Project Archive") + MusEProjectArchive::suffix());
    QString error;
    QVERIFY2(MusEProjectArchive::create(sourceDirectory, archivePath, error), qPrintable(error));
    QVERIFY(QFileInfo::exists(archivePath));
    QVERIFY(QFileInfo(archivePath).size() > 0);

    QProcess listingProcess;
#ifdef Q_OS_WIN
    QString escapedArchivePath = QDir::toNativeSeparators(archivePath);
    escapedArchivePath.replace("'", "''");
    const QString command = QString("Add-Type -AssemblyName System.IO.Compression.FileSystem; "
                                    "$archive = [System.IO.Compression.ZipFile]::OpenRead('%1'); "
                                    "try { $archive.Entries | ForEach-Object { $_.FullName } } "
                                    "finally { $archive.Dispose() }")
        .arg(escapedArchivePath);
    listingProcess.start(QStringLiteral("powershell"),
                         QStringList() << QStringLiteral("-NoProfile") << QStringLiteral("-NonInteractive")
                                       << QStringLiteral("-Command") << command);
#elif defined(Q_OS_MACOS)
    listingProcess.start(QStringLiteral("unzip"),
                         QStringList() << QStringLiteral("-Z1") << archivePath);
#else
    listingProcess.start(QStringLiteral("tar"),
                         QStringList() << QStringLiteral("-tzf") << archivePath);
#endif
    QVERIFY2(listingProcess.waitForStarted(), qPrintable(listingProcess.errorString()));
    QVERIFY2(listingProcess.waitForFinished(), qPrintable(listingProcess.errorString()));
    QCOMPARE(listingProcess.exitStatus(), QProcess::NormalExit);
    QCOMPARE(listingProcess.exitCode(), 0);

    const QStringList entries = QString::fromLocal8Bit(listingProcess.readAllStandardOutput())
                                    .split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    const auto containsEntry = [&entries](const QString& name) {
        return std::any_of(entries.cbegin(), entries.cend(), [&name](const QString& entry) {
            return entry == name || entry.endsWith(QLatin1Char('/') + name);
        });
    };
    QVERIFY(containsEntry(QStringLiteral("song.muse")));
    QVERIFY(containsEntry(QStringLiteral("audio/linked.wav")));
}

void ProjectArchiveTest::missingSourceReturnsError()
{
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());

    const QString missingSource = QDir(temporaryDirectory.path()).filePath(QStringLiteral("missing"));
    const QString archivePath = QDir(temporaryDirectory.path()).filePath(
        QStringLiteral("missing-source") + MusEProjectArchive::suffix());
    QString error;
    QVERIFY(!MusEProjectArchive::create(missingSource, archivePath, error));
    QVERIFY(!error.isEmpty());
}

QTEST_GUILESS_MAIN(ProjectArchiveTest)
#include "projectarchive_test.moc"