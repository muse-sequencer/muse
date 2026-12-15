//=========================================================
//  MusE
//  Linux Music Editor
//  Copyright (C) 1999-2011 Werner Schweer and others
//
//  This program is free software; you can redistribute it and/or modify
//  it under the terms of the GNU General Public License version 2 or
//  (at your option) any later version.
//=========================================================

#ifndef MUSE_AUDACITYIMPORT_H
#define MUSE_AUDACITYIMPORT_H

#include <QString>
#include <QVector>

#include <functional>

namespace MusEGui {

enum class AudacityExportFormat {
    WavFloat32,
    WavPcm24,
    Flac24
};

struct AudacityProjectSummary {
    int trackCount = 0;
    int mutedTrackCount = 0;
    int clipCount = 0;
    int mutedClipCount = 0;
    quint64 uncompressedBytes = 0;
    quint64 uncompressedBytesWithMuted = 0;
};

using AudacityImportProgress = std::function<bool(int, int, const QString&)>;

struct AudacityImportedClip {
    QString fileName;
    double startSeconds = 0.0;
};

struct AudacityImportedTrack {
    QString name;
    bool muted = false;
    QVector<AudacityImportedClip> clips;
};

bool inspectAudacityProject(const QString& projectFile, int sampleRate,
                            AudacityProjectSummary& summary,
                            QString& errorMessage);

bool isAudacityExportFormatSupported(AudacityExportFormat format, int sampleRate, int channels);

bool extractAudacityProject(const QString& projectFile, int sampleRate,
                            const QString& mediaDirectory,
                            QVector<AudacityImportedTrack>& tracks,
                            QString& errorMessage,
                            bool includeMutedTracks = true,
                            AudacityExportFormat format = AudacityExportFormat::WavFloat32,
                            AudacityImportProgress progress = {});

} // namespace MusEGui

#endif // MUSE_AUDACITYIMPORT_H