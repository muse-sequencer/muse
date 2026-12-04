//=========================================================
//  MusE
//  Linux Music Editor
//  Copyright (C) 1999-2011 Werner Schweer and others
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 2 or
//  (at your option) any later version.
//=========================================================

#include "audacityimport.h"

#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStringList>
#include <QTemporaryDir>

#include <sndfile.h>
#include <sqlite3.h>

#include <cmath>
#include <cstdint>
#include <cstring>
#include <iostream>
#include <vector>

namespace {

enum FieldType : uint8_t {
    CharSize = 0,
    StartTag,
    EndTag,
    String,
    Int = 4,
    Double = 10,
    Data = 11,
    Name = 15
};

const QStringList fieldNames {
    QStringLiteral("project"), QStringLiteral("wavetrack"), QStringLiteral("waveclip"),
    QStringLiteral("sequence"), QStringLiteral("waveblock"), QStringLiteral("name"),
    QStringLiteral("channel"), QStringLiteral("linked"), QStringLiteral("rate"),
    QStringLiteral("mute"),
    QStringLiteral("offset"), QStringLiteral("trimLeft"), QStringLiteral("trimRight"),
    QStringLiteral("clipStretchRatio"), QStringLiteral("numsamples"), QStringLiteral("sampleformat"),
    QStringLiteral("start"), QStringLiteral("blockid"), QStringLiteral("time_signature_tempo")
};

uint16_t fieldId(const QString& name)
{
    const int index = fieldNames.indexOf(name);
    return index < 0 ? 0 : static_cast<uint16_t>(index);
}

void appendInteger(QByteArray& data, uint64_t value, size_t size)
{
    for (size_t i = 0; i < size; ++i)
        data.append(static_cast<char>((value >> (8 * i)) & 0xff));
}

void appendName(QByteArray& dictionary, uint16_t id, const QString& name)
{
    const QByteArray text = name.toUtf8();
    dictionary.append(static_cast<char>(Name));
    appendInteger(dictionary, id, 2);
    appendInteger(dictionary, static_cast<uint64_t>(text.size()), 2);
    dictionary.append(text);
}

void startTag(QByteArray& document, const QString& tag)
{
    document.append(static_cast<char>(StartTag));
    appendInteger(document, fieldId(tag), 2);
}

void endTag(QByteArray& document, const QString& tag)
{
    document.append(static_cast<char>(EndTag));
    appendInteger(document, fieldId(tag), 2);
}

void stringAttribute(QByteArray& document, const QString& name, const QString& value)
{
    const QByteArray text = value.toUtf8();
    document.append(static_cast<char>(String));
    appendInteger(document, fieldId(name), 2);
    appendInteger(document, static_cast<uint64_t>(text.size()), 4);
    document.append(text);
}

void integerAttribute(QByteArray& document, const QString& name, int64_t value)
{
    document.append(static_cast<char>(Int));
    appendInteger(document, fieldId(name), 2);
    appendInteger(document, static_cast<uint32_t>(value), 4);
}

void doubleAttribute(QByteArray& document, const QString& name, double value)
{
    uint64_t bits = 0;
    std::memcpy(&bits, &value, sizeof(value));
    document.append(static_cast<char>(Double));
    appendInteger(document, fieldId(name), 2);
    appendInteger(document, bits, 8);
    appendInteger(document, 0, 4);
}

void appendClip(QByteArray& document, double offset, int64_t blockId)
{
    startTag(document, QStringLiteral("waveclip"));
    doubleAttribute(document, QStringLiteral("offset"), offset);
    doubleAttribute(document, QStringLiteral("trimLeft"), 0.0);
    doubleAttribute(document, QStringLiteral("trimRight"), 0.0);
    doubleAttribute(document, QStringLiteral("clipStretchRatio"), 1.0);
    startTag(document, QStringLiteral("sequence"));
    integerAttribute(document, QStringLiteral("numsamples"), 4);
    integerAttribute(document, QStringLiteral("sampleformat"), 0x0004000f);
    startTag(document, QStringLiteral("waveblock"));
    integerAttribute(document, QStringLiteral("start"), 0);
    integerAttribute(document, QStringLiteral("blockid"), blockId);
    endTag(document, QStringLiteral("waveblock"));
    endTag(document, QStringLiteral("sequence"));
    endTag(document, QStringLiteral("waveclip"));
}

void appendTrack(QByteArray& document, const QString& name, int channel,
                 int linked, double offset, int64_t blockId, bool muted = false)
{
    startTag(document, QStringLiteral("wavetrack"));
    stringAttribute(document, QStringLiteral("name"), name);
    integerAttribute(document, QStringLiteral("channel"), channel);
    integerAttribute(document, QStringLiteral("linked"), linked);
    doubleAttribute(document, QStringLiteral("rate"), 48000.0);
    integerAttribute(document, QStringLiteral("mute"), muted ? 1 : 0);
    appendClip(document, offset, blockId);
    endTag(document, QStringLiteral("wavetrack"));
}

bool createProjectDatabase(const QString& path, bool corruptDocument)
{
    QByteArray dictionary;
    dictionary.append(static_cast<char>(CharSize));
    dictionary.append(static_cast<char>(1));
    for (qsizetype i = 0; i < fieldNames.size(); ++i)
        appendName(dictionary, static_cast<uint16_t>(i), fieldNames[i]);

    QByteArray document;
    if (corruptDocument) {
        document.append(static_cast<char>(255));
    } else {
        startTag(document, QStringLiteral("project"));
        doubleAttribute(document, QStringLiteral("time_signature_tempo"), 120.0);
        appendTrack(document, QStringLiteral("Audio"), 0, 1, 0.5, 1);
        appendTrack(document, QStringLiteral("Audio"), 1, 0, 0.5, 2);
        appendTrack(document, QStringLiteral("Silent"), 0, 0, 1.25, -4, true);
        endTag(document, QStringLiteral("project"));
    }

    sqlite3* database = nullptr;
    const QByteArray fileName = QFile::encodeName(path);
    if (sqlite3_open(fileName.constData(), &database) != SQLITE_OK)
        return false;
    const char* schema = "CREATE TABLE project(id INTEGER PRIMARY KEY, dict BLOB, doc BLOB);"
                         "CREATE TABLE sampleblocks(blockid INTEGER PRIMARY KEY, sampleformat INTEGER, samples BLOB);";
    if (sqlite3_exec(database, schema, nullptr, nullptr, nullptr) != SQLITE_OK) {
        sqlite3_close(database);
        return false;
    }

    sqlite3_stmt* insertProject = nullptr;
    if (sqlite3_prepare_v2(database, "INSERT INTO project(id, dict, doc) VALUES(1, ?1, ?2)", -1,
                           &insertProject, nullptr) != SQLITE_OK) {
        sqlite3_close(database);
        return false;
    }
    sqlite3_bind_blob(insertProject, 1, dictionary.constData(), dictionary.size(), SQLITE_TRANSIENT);
    sqlite3_bind_blob(insertProject, 2, document.constData(), document.size(), SQLITE_TRANSIENT);
    bool ok = sqlite3_step(insertProject) == SQLITE_DONE;
    sqlite3_finalize(insertProject);

    if (ok && !corruptDocument) {
        const float leftSamples[] = {0.25f, -0.25f, 0.5f, -0.5f};
        const float rightSamples[] = {1.25f, -0.75f, 0.125f, -0.125f};
        sqlite3_stmt* insertBlock = nullptr;
        if (sqlite3_prepare_v2(database, "INSERT INTO sampleblocks(blockid, sampleformat, samples) VALUES(?1, ?2, ?3)",
                               -1, &insertBlock, nullptr) != SQLITE_OK) {
            sqlite3_close(database);
            return false;
        }
        for (int i = 0; i < 2 && ok; ++i) {
            const float* samples = i == 0 ? leftSamples : rightSamples;
            sqlite3_bind_int64(insertBlock, 1, i + 1);
            sqlite3_bind_int(insertBlock, 2, 0x0004000f);
            sqlite3_bind_blob(insertBlock, 3, samples, sizeof(leftSamples), SQLITE_TRANSIENT);
            ok = sqlite3_step(insertBlock) == SQLITE_DONE;
            sqlite3_reset(insertBlock);
            sqlite3_clear_bindings(insertBlock);
        }
        sqlite3_finalize(insertBlock);
    }
    sqlite3_close(database);
    return ok;
}

bool readWave(const QString& path, SF_INFO& info, std::vector<float>& samples)
{
    SNDFILE* file = sf_open(QFile::encodeName(path).constData(), SFM_READ, &info);
    if (!file)
        return false;
    samples.resize(static_cast<size_t>(info.frames) * static_cast<size_t>(info.channels));
    const sf_count_t read = sf_readf_float(file, samples.data(), info.frames);
    sf_close(file);
    return read == info.frames;
}

bool runImportTest(const QString& directory)
{
    if (!MusEGui::isAudacityExportFormatSupported(MusEGui::AudacityExportFormat::WavFloat32, 48000, 2)
        || MusEGui::isAudacityExportFormatSupported(MusEGui::AudacityExportFormat::Flac24, 0, 2))
        return false;

    const QString projectFile = QDir(directory).filePath(QStringLiteral("test.aup3"));
    const QString mediaDirectory = QDir(directory).filePath(QStringLiteral("media"));
    if (!createProjectDatabase(projectFile, false))
        return false;

    MusEGui::AudacityProjectSummary summary;
    QString errorMessage;
    if (!MusEGui::inspectAudacityProject(projectFile, 48000, summary, errorMessage)
        || summary.trackCount != 2 || summary.mutedTrackCount != 1
        || summary.clipCount != 1 || summary.mutedClipCount != 1
        || summary.uncompressedBytes == 0
        || summary.uncompressedBytesWithMuted <= summary.uncompressedBytes)
        return false;

    QVector<MusEGui::AudacityImportedTrack> tracks;
    if (!MusEGui::extractAudacityProject(projectFile, 48000, mediaDirectory, tracks, errorMessage)) {
        std::cerr << errorMessage.toStdString() << '\n';
        return false;
    }
    if (tracks.size() != 2 || tracks[0].name != QStringLiteral("Audio")
        || tracks[1].name != QStringLiteral("Silent") || tracks[0].clips.size() != 1
        || !tracks[1].muted
        || tracks[1].clips.size() != 1 || std::abs(tracks[0].clips[0].startSeconds - 0.5) > 1e-9
        || std::abs(tracks[1].clips[0].startSeconds - 1.25) > 1e-9
        || QFileInfo(tracks[0].clips[0].fileName).fileName() != QStringLiteral("Audio.wav")
        || QFileInfo(tracks[1].clips[0].fileName).fileName() != QStringLiteral("Silent.wav"))
        return false;

    SF_INFO info{};
    std::vector<float> samples;
    if (!readWave(tracks[0].clips[0].fileName, info, samples)
        || info.samplerate != 48000 || info.channels != 2 || info.frames != 4
        || samples.size() != 8 || std::abs(samples[0] - 0.25f) > 1e-6f
        || std::abs(samples[1] - 1.25f) > 1e-6f || std::abs(samples[6] + 0.5f) > 1e-6f
        || std::abs(samples[7] + 0.125f) > 1e-6f)
        return false;

    if (!readWave(tracks[1].clips[0].fileName, info, samples)
        || info.channels != 1 || info.frames != 4 || samples.size() != 4)
        return false;
    for (float sample : samples) {
        if (std::abs(sample) > 1e-7f)
            return false;
    }

    QVector<MusEGui::AudacityImportedTrack> repeatedTracks;
    if (!MusEGui::extractAudacityProject(projectFile, 48000, mediaDirectory,
                                         repeatedTracks, errorMessage)
        || repeatedTracks.size() != 2
        || QFileInfo(repeatedTracks[0].clips[0].fileName).fileName() != QStringLiteral("Audio_1.wav")
        || QFileInfo(repeatedTracks[1].clips[0].fileName).fileName() != QStringLiteral("Silent_1.wav"))
        return false;

    QVector<MusEGui::AudacityImportedTrack> pcmTracks;
    const QString pcmDirectory = QDir(directory).filePath(QStringLiteral("pcm-media"));
    int progressUpdates = 0;
    if (!MusEGui::extractAudacityProject(projectFile, 48000, pcmDirectory, pcmTracks, errorMessage,
                                         false, MusEGui::AudacityExportFormat::WavPcm24,
                                         [&](int completed, int total, const QString&) {
                                             ++progressUpdates;
                                             return completed == progressUpdates && total == 1;
                                         })
        || pcmTracks.size() != 1 || progressUpdates != 1)
        return false;
    if (!readWave(pcmTracks[0].clips[0].fileName, info, samples)
        || (info.format & SF_FORMAT_SUBMASK) != SF_FORMAT_PCM_24
        || info.channels != 2 || info.frames != 4 || samples.size() != 8
        || QFileInfo(pcmTracks[0].clips[0].fileName).fileName() != QStringLiteral("Audio.wav")
        || std::abs(samples[1] - 1.0f) > 1e-5f)
        return false;

    QVector<MusEGui::AudacityImportedTrack> flacTracks;
    const QString flacDirectory = QDir(directory).filePath(QStringLiteral("flac-media"));
    if (!MusEGui::extractAudacityProject(projectFile, 48000, flacDirectory, flacTracks, errorMessage,
                                         false, MusEGui::AudacityExportFormat::Flac24)
        || flacTracks.size() != 1 || !readWave(flacTracks[0].clips[0].fileName, info, samples)
        || (info.format & SF_FORMAT_TYPEMASK) != SF_FORMAT_FLAC
        || (info.format & SF_FORMAT_SUBMASK) != SF_FORMAT_PCM_24
        || info.channels != 2 || info.frames != 4 || samples.size() != 8
        || QFileInfo(flacTracks[0].clips[0].fileName).fileName() != QStringLiteral("Audio.flac")
        || std::abs(samples[1] - 1.0f) > 1e-5f)
        return false;

    QVector<MusEGui::AudacityImportedTrack> cancelledTracks;
    const QString cancelledDirectory = QDir(directory).filePath(QStringLiteral("cancelled-media"));
    if (MusEGui::extractAudacityProject(projectFile, 48000, cancelledDirectory, cancelledTracks,
                                        errorMessage, true, MusEGui::AudacityExportFormat::WavFloat32,
                                        [](int, int, const QString&) { return false; })
        || !cancelledTracks.isEmpty() || !QDir(cancelledDirectory).entryList(QDir::Files).isEmpty())
        return false;

    QVector<MusEGui::AudacityImportedTrack> resampledTracks;
    const QString resampledDirectory = QDir(directory).filePath(QStringLiteral("resampled-media"));
    if (!MusEGui::extractAudacityProject(projectFile, 96000, resampledDirectory,
                                         resampledTracks, errorMessage)
        || resampledTracks.size() != 2
        || !readWave(resampledTracks[0].clips[0].fileName, info, samples)
        || info.samplerate != 96000 || info.channels != 2 || info.frames != 8)
        return false;
    return true;
}

bool runCorruptProjectTest(const QString& directory)
{
    const QString projectFile = QDir(directory).filePath(QStringLiteral("broken.aup3"));
    const QString mediaDirectory = QDir(directory).filePath(QStringLiteral("broken-media"));
    if (!createProjectDatabase(projectFile, true))
        return false;
    QVector<MusEGui::AudacityImportedTrack> tracks;
    QString errorMessage;
    return !MusEGui::extractAudacityProject(projectFile, 48000, mediaDirectory, tracks, errorMessage)
        && tracks.isEmpty() && !QDir(mediaDirectory).exists();
}

} // namespace

int main(int argc, char** argv)
{
    QCoreApplication application(argc, argv);
    QTemporaryDir directory;
    if (!directory.isValid()) {
        std::cerr << "Could not create temporary test directory.\n";
        return 1;
    }
    if (!runImportTest(directory.path())) {
        std::cerr << "Audacity project import test failed.\n";
        return 1;
    }
    if (!runCorruptProjectTest(directory.path())) {
        std::cerr << "Corrupt Audacity project test failed.\n";
        return 1;
    }
    return 0;
}