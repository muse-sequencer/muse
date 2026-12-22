#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QTemporaryDir>
#include <QtTest>

#include "projecttransfer.h"

namespace {

bool writeFile(const QString& path, const QByteArray& contents)
{
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly))
        return false;
    return file.write(contents) == contents.size();
}

QByteArray readFile(const QString& path)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly))
        return {};
    return file.readAll();
}

}

class ProjectTransferTest : public QObject
{
    Q_OBJECT

private slots:
    void copiesProjectAndLinkedAudioWithUpdatedPaths();
    void moveRemovesSourcesAfterWritingProject();
    void failedProjectWriteRollsBackCopiedFiles();
    void missingAudioLeavesSourcesUntouched();
};

void ProjectTransferTest::copiesProjectAndLinkedAudioWithUpdatedPaths()
{
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());

    const QString sourceDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("source"));
    const QString destinationDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("destination"));
    const QString firstAudioDirectory = QDir(sourceDirectory).filePath(QStringLiteral("first"));
    const QString secondAudioDirectory = QDir(sourceDirectory).filePath(QStringLiteral("second"));
    QVERIFY(QDir().mkpath(firstAudioDirectory));
    QVERIFY(QDir().mkpath(secondAudioDirectory));
    QVERIFY(QDir().mkpath(destinationDirectory));

    const QString projectFile = QDir(sourceDirectory).filePath(QStringLiteral("song.muse"));
    const QString firstAudioFile = QDir(firstAudioDirectory).filePath(QStringLiteral("clip.wav"));
    const QString secondAudioFile = QDir(secondAudioDirectory).filePath(QStringLiteral("clip.wav"));
    QVERIFY(writeFile(projectFile, "original project"));
    QVERIFY(writeFile(firstAudioFile, "first audio"));
    QVERIFY(writeFile(secondAudioFile, "second audio"));

    MusEProjectTransfer::Result result;
    QString error;
    QStringList writtenAudioPaths;
    const bool success = MusEProjectTransfer::transfer(
        projectFile, destinationDirectory, {firstAudioFile, secondAudioFile, firstAudioFile}, {}, false,
        [&writtenAudioPaths](const QString& destinationProjectFile, const QStringList& destinationAudioFiles,
                             QString& writeError) {
            writtenAudioPaths = destinationAudioFiles;
            const QByteArray projectContents = destinationAudioFiles.join(QLatin1Char('\n')).toUtf8();
            if (!writeFile(destinationProjectFile, projectContents)) {
                writeError = QStringLiteral("Could not write test project.");
                return false;
            }
            return true;
        }, result, error);

    QVERIFY2(success, qPrintable(error));
    QCOMPARE(result.audioFilePaths.size(), 2);
    QCOMPARE(writtenAudioPaths, result.audioFilePaths);
    QCOMPARE(QFileInfo(result.audioFilePaths.at(0)).fileName(), QStringLiteral("clip.wav"));
    QCOMPARE(QFileInfo(result.audioFilePaths.at(1)).fileName(), QStringLiteral("clip_2.wav"));
    QCOMPARE(readFile(result.projectFilePath), result.audioFilePaths.join(QLatin1Char('\n')).toUtf8());
    QCOMPARE(readFile(result.audioFilePaths.at(0)), QByteArray("first audio"));
    QCOMPARE(readFile(result.audioFilePaths.at(1)), QByteArray("second audio"));
    QVERIFY(QFileInfo::exists(projectFile));
    QVERIFY(QFileInfo::exists(firstAudioFile));
    QVERIFY(QFileInfo::exists(secondAudioFile));
    QVERIFY(result.failedRemovalPaths.isEmpty());
}

void ProjectTransferTest::moveRemovesSourcesAfterWritingProject()
{
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());

    const QString sourceDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("source"));
    const QString destinationDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("destination"));
    QVERIFY(QDir().mkpath(sourceDirectory));
    QVERIFY(QDir().mkpath(destinationDirectory));

    const QString projectFile = QDir(sourceDirectory).filePath(QStringLiteral("song.muse"));
    const QString audioFile = QDir(sourceDirectory).filePath(QStringLiteral("linked.wav"));
    QVERIFY(writeFile(projectFile, "original project"));
    QVERIFY(writeFile(audioFile, "audio data"));

    bool originalsExistedWhileWriting = false;
    MusEProjectTransfer::Result result;
    QString error;
    const bool success = MusEProjectTransfer::transfer(
        projectFile, destinationDirectory, {audioFile}, {}, true,
        [&originalsExistedWhileWriting, &projectFile, &audioFile](const QString& destinationProjectFile,
                                                                  const QStringList& destinationAudioFiles,
                                                                  QString& writeError) {
            originalsExistedWhileWriting = QFileInfo::exists(projectFile) && QFileInfo::exists(audioFile);
            const QByteArray projectContents = destinationAudioFiles.join(QLatin1Char('\n')).toUtf8();
            if (!writeFile(destinationProjectFile, projectContents)) {
                writeError = QStringLiteral("Could not write test project.");
                return false;
            }
            return true;
        }, result, error);

    QVERIFY2(success, qPrintable(error));
    QVERIFY(originalsExistedWhileWriting);
    QVERIFY(!QFileInfo::exists(projectFile));
    QVERIFY(!QFileInfo::exists(audioFile));
    QVERIFY(QFileInfo::exists(result.projectFilePath));
    QVERIFY(QFileInfo::exists(result.audioFilePaths.first()));
    QCOMPARE(readFile(result.audioFilePaths.first()), QByteArray("audio data"));
    QVERIFY(result.failedRemovalPaths.isEmpty());
}

void ProjectTransferTest::failedProjectWriteRollsBackCopiedFiles()
{
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());

    const QString sourceDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("source"));
    const QString destinationDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("destination"));
    QVERIFY(QDir().mkpath(sourceDirectory));
    QVERIFY(QDir().mkpath(destinationDirectory));

    const QString projectFile = QDir(sourceDirectory).filePath(QStringLiteral("song.muse"));
    const QString audioFile = QDir(sourceDirectory).filePath(QStringLiteral("linked.wav"));
    QVERIFY(writeFile(projectFile, "original project"));
    QVERIFY(writeFile(audioFile, "audio data"));

    MusEProjectTransfer::Result result;
    QString error;
    const bool success = MusEProjectTransfer::transfer(
        projectFile, destinationDirectory, {audioFile}, {}, true,
        [](const QString& destinationProjectFile, const QStringList&, QString& writeError) {
            writeFile(destinationProjectFile, "incomplete project");
            writeError = QStringLiteral("Simulated save failure.");
            return false;
        }, result, error);

    QVERIFY(!success);
    QCOMPARE(error, QStringLiteral("Simulated save failure."));
    QVERIFY(QFileInfo::exists(projectFile));
    QVERIFY(QFileInfo::exists(audioFile));
    QVERIFY(!QFileInfo::exists(QDir(destinationDirectory).filePath(QStringLiteral("song.muse"))));
    QVERIFY(!QFileInfo::exists(QDir(destinationDirectory).filePath(QStringLiteral("audio"))));
    QVERIFY(result.projectFilePath.isEmpty());
}

void ProjectTransferTest::missingAudioLeavesSourcesUntouched()
{
    QTemporaryDir temporaryDirectory;
    QVERIFY(temporaryDirectory.isValid());

    const QString sourceDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("source"));
    const QString destinationDirectory = QDir(temporaryDirectory.path()).filePath(QStringLiteral("destination"));
    QVERIFY(QDir().mkpath(sourceDirectory));
    QVERIFY(QDir().mkpath(destinationDirectory));

    const QString projectFile = QDir(sourceDirectory).filePath(QStringLiteral("song.muse"));
    const QString missingAudioFile = QDir(sourceDirectory).filePath(QStringLiteral("missing.wav"));
    QVERIFY(writeFile(projectFile, "original project"));

    bool writerCalled = false;
    MusEProjectTransfer::Result result;
    QString error;
    const bool success = MusEProjectTransfer::transfer(
        projectFile, destinationDirectory, {missingAudioFile}, {}, true,
        [&writerCalled](const QString&, const QStringList&, QString&) {
            writerCalled = true;
            return true;
        }, result, error);

    QVERIFY(!success);
    QVERIFY(!error.isEmpty());
    QVERIFY(!writerCalled);
    QVERIFY(QFileInfo::exists(projectFile));
    QVERIFY(!QFileInfo::exists(QDir(destinationDirectory).filePath(QStringLiteral("song.muse"))));
}

QTEST_GUILESS_MAIN(ProjectTransferTest)
#include "projecttransfer_test.moc"