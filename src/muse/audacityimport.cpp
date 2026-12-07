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

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QHash>
#include <QObject>
#include <QPair>
#include <QStringList>

#include <sndfile.h>
#include <samplerate.h>
#include <sqlite3.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>
#include <optional>
#include <vector>

namespace {

enum class FieldType : uint8_t {
    CharSize = 0,
    StartTag,
    EndTag,
    String,
    Int,
    Bool,
    Long,
    LongLong,
    SizeT,
    Float,
    Double,
    Data,
    Raw,
    Push,
    Pop,
    Name,
    Blob
};

struct XmlValue {
    FieldType type = FieldType::String;
    int64_t integer = 0;
    double real = 0.0;
    QString text;
};

struct XmlNode {
    QString tag;
    QHash<QString, XmlValue> attributes;
    QVector<XmlNode> children;
};

struct SequenceBlock {
    int64_t start = 0;
    int64_t id = 0;
    int64_t length = 0;
};

struct Sequence {
    int64_t sampleCount = 0;
    uint32_t sampleFormat = 0;
    QVector<SequenceBlock> blocks;
};

struct ProjectClip {
    QString name;
    double offset = 0.0;
    double trimLeft = 0.0;
    double trimRight = 0.0;
    double stretchRatio = 1.0;
    std::optional<double> rawAudioTempo;
    std::optional<double> clipTempo;
    bool stretchToMatchTempo = true;
    QVector<Sequence> sequences;
};

struct ProjectTrack {
    QString name;
    int channel = 0;
    int64_t linked = 0;
    double rate = 0.0;
    bool muted = false;
    QVector<ProjectClip> clips;
};

struct ProjectDocument {
    double rate = 0.0;
    double tempo = 120.0;
    QVector<ProjectTrack> tracks;
};

QString decodeText(const char* bytes, qsizetype length, uint8_t charSize)
{
    if (charSize == 1)
        return QString::fromUtf8(bytes, length);

    if (charSize == 2) {
        QVector<char16_t> text;
        text.reserve(length / 2);
        for (qsizetype i = 0; i + 1 < length; i += 2) {
            const auto* data = reinterpret_cast<const uint8_t*>(bytes + i);
            text.push_back(static_cast<char16_t>(data[0] | (uint16_t(data[1]) << 8)));
        }
        return QString::fromUtf16(text.constData(), text.size());
    }

    QVector<uint> text;
    text.reserve(length / 4);
    for (qsizetype i = 0; i + 3 < length; i += 4) {
        const auto* data = reinterpret_cast<const uint8_t*>(bytes + i);
        text.push_back(uint(data[0]) | (uint(data[1]) << 8) | (uint(data[2]) << 16) | (uint(data[3]) << 24));
    }
    return QString::fromUcs4(reinterpret_cast<const char32_t*>(text.constData()), text.size());
}

class BinaryReader {
public:
    explicit BinaryReader(const QByteArray& bytes)
        : _bytes(bytes)
    {
    }

    qsizetype position() const { return _position; }
    bool has(qsizetype count) const { return count >= 0 && _position <= _bytes.size() - count; }

    bool read(size_t count, uint64_t& value)
    {
        if (count > static_cast<size_t>(std::numeric_limits<qsizetype>::max()) || !has(static_cast<qsizetype>(count)))
            return false;
        value = 0;
        const auto* bytes = reinterpret_cast<const uint8_t*>(_bytes.constData() + _position);
        for (size_t i = 0; i < count; ++i)
            value |= static_cast<uint64_t>(bytes[i]) << (8 * i);
        _position += static_cast<qsizetype>(count);
        return true;
    }

    const char* current() const { return _bytes.constData() + _position; }
    void skip(qsizetype count) { _position += count; }

private:
    const QByteArray& _bytes;
    qsizetype _position = 0;
};

bool isAttribute(FieldType type)
{
    switch (type) {
    case FieldType::String:
    case FieldType::Int:
    case FieldType::Bool:
    case FieldType::Long:
    case FieldType::LongLong:
    case FieldType::SizeT:
    case FieldType::Float:
    case FieldType::Double:
    case FieldType::Blob:
        return true;
    default:
        return false;
    }
}

qsizetype fixedValueSize(FieldType type)
{
    switch (type) {
    case FieldType::Bool:
        return 1;
    case FieldType::Int:
    case FieldType::Long:
    case FieldType::SizeT:
        return 4;
    case FieldType::LongLong:
        return 8;
    case FieldType::Float:
        return 4;
    case FieldType::Double:
        return 12;
    default:
        return 0;
    }
}

bool readBinaryXml(const QByteArray& dictionary, const QByteArray& document,
                   QVector<XmlNode>& elements, QString& errorMessage)
{
    QByteArray bytes = dictionary;
    bytes.append(document);

    BinaryReader reader(bytes);
    QHash<uint16_t, QString> names;
    QVector<QHash<uint16_t, QString>> savedNames;
    XmlNode root;
    QVector<XmlNode*> openNodes{&root};
    uint8_t charSize = 0;

    auto fail = [&]() {
        errorMessage = QObject::tr("The Audacity project document is damaged at byte %1.").arg(reader.position());
        return false;
    };

    auto readName = [&](QString& name) {
        uint64_t id = 0;
        if (!reader.read(2, id) || !names.contains(static_cast<uint16_t>(id)))
            return false;
        name = names.value(static_cast<uint16_t>(id));
        return true;
    };

    while (reader.position() < bytes.size()) {
        uint64_t rawType = 0;
        if (!reader.read(1, rawType))
            return fail();
        const FieldType type = static_cast<FieldType>(rawType);

        if (type == FieldType::CharSize) {
            uint64_t value = 0;
            if (!reader.read(1, value) || (value != 1 && value != 2 && value != 4))
                return fail();
            charSize = static_cast<uint8_t>(value);
        } else if (type == FieldType::Push) {
            savedNames.push_back(std::move(names));
            names.clear();
        } else if (type == FieldType::Pop) {
            if (savedNames.isEmpty())
                return fail();
            names = std::move(savedNames.back());
            savedNames.pop_back();
        } else if (type == FieldType::Name) {
            uint64_t id = 0;
            uint64_t length = 0;
            if (charSize == 0 || !reader.read(2, id) || !reader.read(2, length)
                || length > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())
                || !reader.has(static_cast<qsizetype>(length)))
                return fail();
            names.insert(static_cast<uint16_t>(id), decodeText(reader.current(), static_cast<qsizetype>(length), charSize));
            reader.skip(static_cast<qsizetype>(length));
        } else if (type == FieldType::StartTag) {
            QString tag;
            if (!readName(tag) || openNodes.size() > 64)
                return fail();
            XmlNode* parent = openNodes.back();
            parent->children.push_back(XmlNode());
            parent->children.back().tag = std::move(tag);
            openNodes.push_back(&parent->children.back());
        } else if (type == FieldType::EndTag) {
            QString tag;
            if (!readName(tag) || openNodes.size() < 2 || openNodes.back()->tag != tag)
                return fail();
            openNodes.pop_back();
        } else if (type == FieldType::Data || type == FieldType::Raw) {
            uint64_t length = 0;
            if (charSize == 0 || !reader.read(4, length)
                || length > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())
                || !reader.has(static_cast<qsizetype>(length)))
                return fail();
            reader.skip(static_cast<qsizetype>(length));
        } else {
            if (!isAttribute(type) || openNodes.size() < 2)
                return fail();
            QString attributeName;
            if (!readName(attributeName))
                return fail();

            XmlValue value;
            value.type = type;
            if (type == FieldType::String || type == FieldType::Blob) {
                uint64_t length = 0;
                if (!reader.read(4, length)
                    || length > static_cast<uint64_t>(std::numeric_limits<qsizetype>::max())
                    || !reader.has(static_cast<qsizetype>(length))
                    || (type == FieldType::String && charSize == 0))
                    return fail();
                if (type == FieldType::String)
                    value.text = decodeText(reader.current(), static_cast<qsizetype>(length), charSize);
                reader.skip(static_cast<qsizetype>(length));
            } else {
                uint64_t rawValue = 0;
                if (type == FieldType::Float) {
                    uint64_t digits = 0;
                    if (!reader.read(4, rawValue) || !reader.read(4, digits))
                        return fail();
                    const uint32_t bits = static_cast<uint32_t>(rawValue);
                    float real = 0.0f;
                    std::memcpy(&real, &bits, sizeof(real));
                    value.real = real;
                } else if (type == FieldType::Double) {
                    uint64_t digits = 0;
                    if (!reader.read(8, rawValue) || !reader.read(4, digits))
                        return fail();
                    std::memcpy(&value.real, &rawValue, sizeof(value.real));
                } else if (!reader.read(static_cast<size_t>(fixedValueSize(type)), rawValue)) {
                    return fail();
                }
                if (type == FieldType::Bool)
                    value.integer = static_cast<int64_t>(rawValue);
                else if (type == FieldType::Int || type == FieldType::Long)
                    value.integer = static_cast<int32_t>(rawValue & 0xffffffffu);
                else if (type == FieldType::SizeT)
                    value.integer = static_cast<int64_t>(rawValue);
                else if (type == FieldType::LongLong)
                    value.integer = static_cast<int64_t>(rawValue);
            }
            openNodes.back()->attributes.insert(attributeName, value);
        }
    }

    if (openNodes.size() != 1)
        return fail();
    elements = std::move(root.children);
    return true;
}

const XmlValue* attribute(const XmlNode& node, const QString& name)
{
    const auto it = node.attributes.constFind(name);
    return it == node.attributes.cend() ? nullptr : &it.value();
}

std::optional<int64_t> integerAttribute(const XmlNode& node, const QString& name)
{
    const XmlValue* value = attribute(node, name);
    if (!value)
        return std::nullopt;
    switch (value->type) {
    case FieldType::Int:
    case FieldType::Bool:
    case FieldType::Long:
    case FieldType::LongLong:
    case FieldType::SizeT:
        return value->integer;
    case FieldType::Float:
    case FieldType::Double:
        if (std::isfinite(value->real))
            return static_cast<int64_t>(std::llround(value->real));
        return std::nullopt;
    case FieldType::String: {
        bool ok = false;
        const int64_t parsed = value->text.toLongLong(&ok);
        if (ok)
            return parsed;
        break;
    }
    default:
        break;
    }
    return std::nullopt;
}

std::optional<double> doubleAttribute(const XmlNode& node, const QString& name)
{
    const XmlValue* value = attribute(node, name);
    if (!value)
        return std::nullopt;
    switch (value->type) {
    case FieldType::Float:
    case FieldType::Double:
        return value->real;
    case FieldType::Int:
    case FieldType::Bool:
    case FieldType::Long:
    case FieldType::LongLong:
    case FieldType::SizeT:
        return static_cast<double>(value->integer);
    case FieldType::String: {
        bool ok = false;
        const double parsed = value->text.toDouble(&ok);
        if (ok)
            return parsed;
        break;
    }
    default:
        break;
    }
    return std::nullopt;
}

QString stringAttribute(const XmlNode& node, const QString& name)
{
    const XmlValue* value = attribute(node, name);
    return value && value->type == FieldType::String ? value->text : QString();
}

bool readSequence(const XmlNode& node, Sequence& sequence, QString& errorMessage)
{
    sequence.sampleCount = integerAttribute(node, QStringLiteral("numsamples")).value_or(0);
    sequence.sampleFormat = static_cast<uint32_t>(integerAttribute(node, QStringLiteral("sampleformat")).value_or(0));
    if (sequence.sampleCount < 0) {
        errorMessage = QObject::tr("An Audacity audio sequence has an invalid sample count.");
        return false;
    }

    QVector<std::optional<int64_t>> writtenLengths;
    for (const XmlNode& child : node.children) {
        if (child.tag != QStringLiteral("waveblock"))
            continue;
        SequenceBlock block;
        block.start = integerAttribute(child, QStringLiteral("start")).value_or(-1);
        block.id = integerAttribute(child, QStringLiteral("blockid")).value_or(0);
        if (block.start < 0 || block.start > sequence.sampleCount
            || (!sequence.blocks.isEmpty() && block.start < sequence.blocks.back().start)) {
            errorMessage = QObject::tr("An Audacity audio block has an invalid position.");
            return false;
        }
        sequence.blocks.push_back(block);
        writtenLengths.push_back(integerAttribute(child, QStringLiteral("length")));
    }

    for (qsizetype i = 0; i < sequence.blocks.size(); ++i) {
        const int64_t nextStart = i + 1 < sequence.blocks.size()
            ? sequence.blocks[i + 1].start : sequence.sampleCount;
        const int64_t length = writtenLengths[i].value_or(nextStart - sequence.blocks[i].start);
        if (length < 0 || length > sequence.sampleCount - sequence.blocks[i].start) {
            errorMessage = QObject::tr("An Audacity audio block has an invalid length.");
            return false;
        }
        sequence.blocks[i].length = length;
    }
    return true;
}

bool readClip(const XmlNode& node, ProjectClip& clip, QString& errorMessage)
{
    clip.name = stringAttribute(node, QStringLiteral("name"));
    clip.offset = doubleAttribute(node, QStringLiteral("offset")).value_or(0.0);
    clip.trimLeft = doubleAttribute(node, QStringLiteral("trimLeft")).value_or(0.0);
    clip.trimRight = doubleAttribute(node, QStringLiteral("trimRight")).value_or(0.0);
    clip.stretchRatio = doubleAttribute(node, QStringLiteral("clipStretchRatio")).value_or(1.0);
    clip.rawAudioTempo = doubleAttribute(node, QStringLiteral("rawAudioTempo"));
    clip.clipTempo = doubleAttribute(node, QStringLiteral("clipTempo"));
    if (const auto stretch = integerAttribute(node, QStringLiteral("clipStretchToMatchTempo")))
        clip.stretchToMatchTempo = *stretch != 0;
    else if (const XmlValue* value = attribute(node, QStringLiteral("clipStretchToMatchTempo")); value && value->type == FieldType::String)
        clip.stretchToMatchTempo = value->text != QStringLiteral("false");

    if (!std::isfinite(clip.offset) || !std::isfinite(clip.trimLeft) || !std::isfinite(clip.trimRight)
        || !std::isfinite(clip.stretchRatio) || clip.trimLeft < 0.0 || clip.trimRight < 0.0) {
        errorMessage = QObject::tr("An Audacity clip has invalid timing information.");
        return false;
    }

    for (const XmlNode& child : node.children) {
        if (child.tag == QStringLiteral("sequence")) {
            Sequence sequence;
            if (!readSequence(child, sequence, errorMessage))
                return false;
            clip.sequences.push_back(std::move(sequence));
        }
    }
    return true;
}

bool readProjectDocument(const QVector<XmlNode>& elements, ProjectDocument& project, QString& errorMessage)
{
    const XmlNode* root = nullptr;
    for (const XmlNode& element : elements) {
        if (element.tag == QStringLiteral("project")) {
            root = &element;
            break;
        }
    }
    if (!root) {
        errorMessage = QObject::tr("The selected file does not contain an Audacity project document.");
        return false;
    }

    project.rate = doubleAttribute(*root, QStringLiteral("rate")).value_or(0.0);
    project.tempo = doubleAttribute(*root, QStringLiteral("time_signature_tempo")).value_or(120.0);
    for (const XmlNode& child : root->children) {
        if (child.tag != QStringLiteral("wavetrack"))
            continue;
        ProjectTrack track;
        track.name = stringAttribute(child, QStringLiteral("name"));
        track.channel = static_cast<int>(integerAttribute(child, QStringLiteral("channel")).value_or(0));
        track.linked = integerAttribute(child, QStringLiteral("linked")).value_or(0);
        track.rate = doubleAttribute(child, QStringLiteral("rate")).value_or(project.rate);
        track.muted = integerAttribute(child, QStringLiteral("mute"))
            .value_or(integerAttribute(child, QStringLiteral("muted")).value_or(0)) != 0;
        if (const XmlValue* value = attribute(child, QStringLiteral("mute")); value && value->type == FieldType::String)
            track.muted = value->text != QStringLiteral("0")
                && value->text.compare(QStringLiteral("false"), Qt::CaseInsensitive) != 0;
        if (!std::isfinite(track.rate) || track.rate < 0.0) {
            errorMessage = QObject::tr("An Audacity track has an invalid sample rate.");
            return false;
        }
        for (const XmlNode& clipNode : child.children) {
            if (clipNode.tag != QStringLiteral("waveclip"))
                continue;
            ProjectClip clip;
            if (!readClip(clipNode, clip, errorMessage))
                return false;
            track.clips.push_back(std::move(clip));
        }
        project.tracks.push_back(std::move(track));
    }
    if (project.tracks.isEmpty()) {
        errorMessage = QObject::tr("The Audacity project contains no audio tracks.");
        return false;
    }
    return true;
}

bool readProjectDatabase(const QString& path, sqlite3*& database,
                         ProjectDocument& project, QString& errorMessage)
{
    sqlite3* rawDatabase = nullptr;
    const QByteArray fileName = QFile::encodeName(path);
    const int openResult = sqlite3_open_v2(fileName.constData(), &rawDatabase, SQLITE_OPEN_READONLY, nullptr);
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> ownedDatabase(rawDatabase, sqlite3_close);
    if (openResult != SQLITE_OK) {
        errorMessage = QObject::tr("Cannot open the Audacity project database: %1")
            .arg(rawDatabase ? QString::fromUtf8(sqlite3_errmsg(rawDatabase)) : QObject::tr("not a database file"));
        return false;
    }
    sqlite3_busy_timeout(rawDatabase, 5000);
    if (sqlite3_exec(rawDatabase, "BEGIN", nullptr, nullptr, nullptr) != SQLITE_OK) {
        errorMessage = QObject::tr("Cannot read the Audacity project database: %1").arg(QString::fromUtf8(sqlite3_errmsg(rawDatabase)));
        return false;
    }

    sqlite3_stmt* rawStatement = nullptr;
    const char* query = "SELECT dict, doc FROM project WHERE id = 1";
    if (sqlite3_prepare_v2(rawDatabase, query, -1, &rawStatement, nullptr) != SQLITE_OK) {
        errorMessage = QObject::tr("The file is not a supported Audacity project: %1").arg(QString::fromUtf8(sqlite3_errmsg(rawDatabase)));
        return false;
    }
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(rawStatement, sqlite3_finalize);
    if (sqlite3_step(rawStatement) != SQLITE_ROW) {
        errorMessage = QObject::tr("The Audacity project does not contain a saved project document.");
        return false;
    }

    const int dictionarySize = sqlite3_column_bytes(rawStatement, 0);
    const int documentSize = sqlite3_column_bytes(rawStatement, 1);
    const auto* dictionaryData = static_cast<const char*>(sqlite3_column_blob(rawStatement, 0));
    const auto* documentData = static_cast<const char*>(sqlite3_column_blob(rawStatement, 1));
    if (dictionarySize <= 0 || documentSize <= 0 || !dictionaryData || !documentData) {
        errorMessage = QObject::tr("The Audacity project document is empty or damaged.");
        return false;
    }

    const QByteArray dictionary(dictionaryData, dictionarySize);
    const QByteArray document(documentData, documentSize);
    QVector<XmlNode> elements;
    if (!readBinaryXml(dictionary, document, elements, errorMessage)
        || !readProjectDocument(elements, project, errorMessage))
        return false;

    database = ownedDatabase.release();
    return true;
}

bool readSampleBlock(sqlite3* database, int64_t id, uint32_t& sampleFormat,
                     QByteArray& samples, QString& errorMessage)
{
    sqlite3_stmt* rawStatement = nullptr;
    if (sqlite3_prepare_v2(database, "SELECT sampleformat, samples FROM sampleblocks WHERE blockid = ?1", -1,
                           &rawStatement, nullptr) != SQLITE_OK) {
        errorMessage = QObject::tr("Cannot read Audacity audio blocks: %1").arg(QString::fromUtf8(sqlite3_errmsg(database)));
        return false;
    }
    std::unique_ptr<sqlite3_stmt, decltype(&sqlite3_finalize)> statement(rawStatement, sqlite3_finalize);
    sqlite3_bind_int64(rawStatement, 1, id);
    if (sqlite3_step(rawStatement) != SQLITE_ROW) {
        errorMessage = QObject::tr("An audio block referenced by the Audacity project is missing.");
        return false;
    }
    sampleFormat = static_cast<uint32_t>(sqlite3_column_int64(rawStatement, 0));
    const int size = sqlite3_column_bytes(rawStatement, 1);
    const auto* data = static_cast<const char*>(sqlite3_column_blob(rawStatement, 1));
    if (size < 0 || (size > 0 && !data)) {
        errorMessage = QObject::tr("An Audacity audio block is damaged.");
        return false;
    }
    samples.clear();
    if (size > 0)
        samples.append(data, size);
    return true;
}

bool convertSampleBlock(uint32_t format, const QByteArray& bytes, std::vector<float>& samples,
                        QString& errorMessage)
{
    size_t bytesPerSample = 0;
    if (format == 0x00020001)
        bytesPerSample = 2;
    else if (format == 0x00040001 || format == 0x0004000f)
        bytesPerSample = 4;
    else {
        errorMessage = QObject::tr("The Audacity project uses an unsupported audio sample format.");
        return false;
    }
    if (bytes.size() % static_cast<qsizetype>(bytesPerSample) != 0) {
        errorMessage = QObject::tr("An Audacity audio block has an invalid size.");
        return false;
    }

    const qsizetype sampleCount = bytes.size() / static_cast<qsizetype>(bytesPerSample);
    samples.resize(static_cast<size_t>(sampleCount));
    const auto* data = reinterpret_cast<const uint8_t*>(bytes.constData());
    for (qsizetype i = 0; i < sampleCount; ++i) {
        float sample = 0.0f;
        if (format == 0x00020001) {
            const uint16_t bits = uint16_t(data[i * 2]) | (uint16_t(data[i * 2 + 1]) << 8);
            int16_t value = 0;
            std::memcpy(&value, &bits, sizeof(value));
            sample = static_cast<float>(value) / 32768.0f;
        } else if (format == 0x00040001) {
            uint32_t bits = uint32_t(data[i * 4]) | (uint32_t(data[i * 4 + 1]) << 8)
                | (uint32_t(data[i * 4 + 2]) << 16) | (uint32_t(data[i * 4 + 3]) << 24);
            if (bits & 0x00800000u)
                bits |= 0xff000000u;
            const int32_t value = static_cast<int32_t>(bits);
            sample = static_cast<float>(value) / 8388608.0f;
        } else {
            const uint32_t bits = uint32_t(data[i * 4]) | (uint32_t(data[i * 4 + 1]) << 8)
                | (uint32_t(data[i * 4 + 2]) << 16) | (uint32_t(data[i * 4 + 3]) << 24);
            std::memcpy(&sample, &bits, sizeof(sample));
        }
        samples[static_cast<size_t>(i)] = std::isfinite(sample) ? sample : 0.0f;
    }
    return true;
}

bool readSequenceSamples(sqlite3* database, const Sequence& sequence,
                         std::vector<float>& samples, QString& errorMessage)
{
    if (static_cast<uint64_t>(sequence.sampleCount) > std::numeric_limits<size_t>::max() / sizeof(float)) {
        errorMessage = QObject::tr("An Audacity audio sequence is too large to import.");
        return false;
    }
    samples.assign(static_cast<size_t>(sequence.sampleCount), 0.0f);
    for (const SequenceBlock& block : sequence.blocks) {
        if (block.id <= 0 || block.length == 0)
            continue;
        uint32_t format = 0;
        QByteArray bytes;
        if (!readSampleBlock(database, block.id, format, bytes, errorMessage))
            return false;
        std::vector<float> blockSamples;
        if (!convertSampleBlock(format, bytes, blockSamples, errorMessage))
            return false;
        if (static_cast<uint64_t>(block.length) > blockSamples.size()) {
            errorMessage = QObject::tr("An Audacity audio block contains fewer samples than the project requires.");
            return false;
        }
        const size_t start = static_cast<size_t>(block.start);
        const size_t length = static_cast<size_t>(block.length);
        std::copy_n(blockSamples.begin(), length, samples.begin() + static_cast<std::ptrdiff_t>(start));
    }
    return true;
}

bool loadTrimmedSequence(sqlite3* database, const ProjectClip& clip, const Sequence& sequence,
                         double rate, std::vector<float>& samples, QString& errorMessage)
{
    if (!readSequenceSamples(database, sequence, samples, errorMessage))
        return false;
    const int64_t trimLeft = std::clamp<int64_t>(static_cast<int64_t>(std::llround(clip.trimLeft * rate)), 0, samples.size());
    const int64_t trimRight = std::clamp<int64_t>(static_cast<int64_t>(std::llround(clip.trimRight * rate)), 0, samples.size() - trimLeft);
    const auto begin = samples.begin() + static_cast<std::ptrdiff_t>(trimLeft);
    const auto end = samples.end() - static_cast<std::ptrdiff_t>(trimRight);
    std::vector<float> trimmed(begin, end);
    samples.swap(trimmed);
    return true;
}

double effectiveStretchRatio(const ProjectClip& clip, double projectTempo)
{
    double ratio = clip.stretchRatio;
    if (!clip.rawAudioTempo)
        return ratio;
    std::optional<double> tempo = clip.clipTempo;
    if (!tempo && clip.stretchToMatchTempo)
        tempo = projectTempo;
    const double rawTempo = *clip.rawAudioTempo;
    if (tempo && std::isfinite(*tempo) && *tempo > 0.0 && std::isfinite(rawTempo) && rawTempo > 0.0)
        ratio *= rawTempo / *tempo;
    return ratio;
}

bool isLinkedStereoPair(const QVector<ProjectTrack>& tracks, qsizetype index)
{
    return index + 1 < tracks.size() && tracks[index].channel == 0 && tracks[index].linked != 0
        && tracks[index + 1].channel == 1 && tracks[index + 1].name == tracks[index].name;
}

QVector<QPair<const ProjectClip*, const ProjectClip*>> clipPairsForTrack(
    const ProjectTrack& leftTrack, const ProjectTrack* rightTrack)
{
    QVector<QPair<const ProjectClip*, const ProjectClip*>> clips;
    QVector<bool> usedRightClips;
    if (rightTrack)
        usedRightClips.fill(false, rightTrack->clips.size());

    for (const ProjectClip& clip : leftTrack.clips) {
        const ProjectClip* rightClip = nullptr;
        if (rightTrack) {
            const double start = clip.offset + clip.trimLeft;
            for (qsizetype i = 0; i < rightTrack->clips.size(); ++i) {
                if (!usedRightClips[i]
                    && std::abs((rightTrack->clips[i].offset + rightTrack->clips[i].trimLeft) - start) < 1e-6) {
                    rightClip = &rightTrack->clips[i];
                    usedRightClips[i] = true;
                    break;
                }
            }
        }
        clips.push_back(qMakePair(&clip, rightClip));
    }
    if (rightTrack) {
        for (qsizetype i = 0; i < rightTrack->clips.size(); ++i) {
            if (!usedRightClips[i])
                clips.push_back(qMakePair(static_cast<const ProjectClip*>(nullptr), &rightTrack->clips[i]));
        }
    }
    return clips;
}

long double estimatedFrames(const ProjectClip* clip, const ProjectTrack* track,
                            double projectTempo, int targetRate)
{
    if (!clip || !track || track->rate <= 0.0)
        return 0.0L;
    const double stretch = effectiveStretchRatio(*clip, projectTempo);
    const long double ratio = static_cast<long double>(targetRate) / track->rate * stretch;
    if (!std::isfinite(ratio) || ratio <= 0.0L)
        return 0.0L;

    const long double trimLeft = std::max(0.0L,
        std::round(static_cast<long double>(clip->trimLeft) * track->rate));
    const long double trimRight = std::max(0.0L,
        std::round(static_cast<long double>(clip->trimRight) * track->rate));
    long double frames = 0.0L;
    for (const Sequence& sequence : clip->sequences) {
        const long double sourceFrames = std::max(0.0L,
            static_cast<long double>(sequence.sampleCount) - trimLeft - trimRight);
        frames = std::max(frames, std::ceil(sourceFrames * ratio));
    }
    return frames;
}

uint64_t estimatedUncompressedBytes(const ProjectTrack& leftTrack, const ProjectTrack* rightTrack,
                                   double projectTempo, int targetRate)
{
    uint64_t total = 0;
    bool embeddedStereo = false;
    for (const ProjectClip& clip : leftTrack.clips)
        embeddedStereo = embeddedStereo || clip.sequences.size() > 1;
    if (rightTrack) {
        for (const ProjectClip& clip : rightTrack->clips)
            embeddedStereo = embeddedStereo || clip.sequences.size() > 1;
    }
    for (const auto& clipPair : clipPairsForTrack(leftTrack, rightTrack)) {
        const ProjectClip* leftClip = clipPair.first;
        const ProjectClip* rightClip = clipPair.second;
        const ProjectClip* reference = leftClip && !leftClip->sequences.isEmpty() ? leftClip : rightClip;
        if (!reference || reference->sequences.isEmpty())
            continue;

        const int channels = rightTrack || embeddedStereo ? 2 : 1;
        const long double frames = std::max(
            estimatedFrames(leftClip, leftClip ? &leftTrack : nullptr, projectTempo, targetRate),
            estimatedFrames(rightClip, rightClip ? rightTrack : nullptr, projectTempo, targetRate));
        const long double bytes = frames * channels * sizeof(float) + 44.0L;
        const uint64_t clipBytes = bytes >= static_cast<long double>(std::numeric_limits<uint64_t>::max())
            ? std::numeric_limits<uint64_t>::max() : static_cast<uint64_t>(bytes);
        if (clipBytes > std::numeric_limits<uint64_t>::max() - total)
            return std::numeric_limits<uint64_t>::max();
        total += clipBytes;
    }
    return total;
}

uint64_t addBytes(uint64_t current, uint64_t addition)
{
    return addition > std::numeric_limits<uint64_t>::max() - current
        ? std::numeric_limits<uint64_t>::max() : current + addition;
}

int audioClipCount(const ProjectTrack& leftTrack, const ProjectTrack* rightTrack)
{
    int count = 0;
    for (const auto& clipPair : clipPairsForTrack(leftTrack, rightTrack)) {
        const ProjectClip* reference = clipPair.first;
        if (!reference || reference->sequences.isEmpty())
            reference = clipPair.second;
        if (reference && !reference->sequences.isEmpty() && count < std::numeric_limits<int>::max())
            ++count;
    }
    return count;
}

bool writeWaveFile(const QString& path, const std::vector<float>& left,
                   const std::vector<float>& right, int channels, int sourceRate,
                   int targetRate, double stretchRatio, MusEGui::AudacityExportFormat format,
                   QString& errorMessage)
{
    const size_t frames = channels == 2 ? std::max(left.size(), right.size()) : left.size();
    if (frames == 0)
        return true;
    if (frames > static_cast<size_t>(std::numeric_limits<long>::max())) {
        errorMessage = QObject::tr("An Audacity clip is too long to import.");
        return false;
    }
    if (frames > std::numeric_limits<size_t>::max() / sizeof(float) / static_cast<size_t>(channels)) {
        errorMessage = QObject::tr("An Audacity clip is too large to import.");
        return false;
    }

    std::vector<float> input(frames * static_cast<size_t>(channels), 0.0f);
    for (size_t i = 0; i < frames; ++i) {
        if (i < left.size())
            input[i * static_cast<size_t>(channels)] = left[i];
        if (channels == 2 && i < right.size())
            input[i * 2 + 1] = right[i];
    }

    const double ratio = (static_cast<double>(targetRate) / sourceRate) * stretchRatio;
    if (!std::isfinite(ratio) || ratio <= 0.0) {
        errorMessage = QObject::tr("An Audacity clip has an invalid stretch ratio.");
        return false;
    }
    if (ratio > 100.0 || ratio < 0.01) {
        errorMessage = QObject::tr("An Audacity clip's sample-rate conversion ratio is outside the supported range.");
        return false;
    }

    std::vector<float> converted;
    sf_count_t outputFrames = static_cast<sf_count_t>(frames);
    if (std::abs(ratio - 1.0) > 1e-12) {
        const long double capacity = std::ceil(static_cast<long double>(frames) * ratio) + 1024.0L;
        if (capacity > static_cast<long double>(std::numeric_limits<long>::max())
            || capacity * channels > static_cast<long double>(std::numeric_limits<size_t>::max() / sizeof(float))) {
            errorMessage = QObject::tr("A resampled Audacity clip is too large to import.");
            return false;
        }
        converted.resize(static_cast<size_t>(capacity) * static_cast<size_t>(channels));
        SRC_DATA data{};
        data.data_in = input.data();
        data.input_frames = static_cast<long>(frames);
        data.data_out = converted.data();
        data.output_frames = static_cast<long>(capacity);
        data.src_ratio = ratio;
        data.end_of_input = 1;
        const int result = src_simple(&data, SRC_SINC_BEST_QUALITY, channels);
        if (result != 0) {
            errorMessage = QObject::tr("Could not resample an Audacity audio clip: %1").arg(QString::fromLocal8Bit(src_strerror(result)));
            return false;
        }
        outputFrames = data.output_frames_gen;
    } else {
        converted.swap(input);
    }

    SF_INFO info{};
    info.channels = channels;
    info.samplerate = targetRate;
    switch (format) {
    case MusEGui::AudacityExportFormat::WavFloat32:
        info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
        break;
    case MusEGui::AudacityExportFormat::WavPcm24:
        info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_24;
        break;
    case MusEGui::AudacityExportFormat::Flac24:
        info.format = SF_FORMAT_FLAC | SF_FORMAT_PCM_24;
        break;
    }
    if (!MusEGui::isAudacityExportFormatSupported(format, info.samplerate, info.channels)) {
        errorMessage = QObject::tr("The selected audio format is not supported for %1 Hz audio with %2 channel(s).")
            .arg(info.samplerate).arg(info.channels);
        return false;
    }
    SNDFILE* file = sf_open(QFile::encodeName(path).constData(), SFM_WRITE, &info);
    if (!file) {
        QFile::remove(path);
        errorMessage = QObject::tr("Could not create an imported Audacity audio file: %1").arg(QString::fromLocal8Bit(sf_strerror(nullptr)));
        return false;
    }
    if (format != MusEGui::AudacityExportFormat::WavFloat32) {
        for (float& sample : converted)
            sample = std::clamp(sample, -1.0f, 1.0f);
    }
    const sf_count_t written = sf_writef_float(file, converted.data(), outputFrames);
    const QString writeError = QString::fromLocal8Bit(sf_strerror(file));
    const int closeResult = sf_close(file);
    if (written != outputFrames || closeResult != 0) {
        QFile::remove(path);
        if (written != outputFrames) {
            errorMessage = QObject::tr("Could not write all audio frames (%1 of %2): %3")
                .arg(written).arg(outputFrames).arg(writeError);
        } else {
            errorMessage = QObject::tr("Could not finalize an imported Audacity audio file: %1")
                .arg(writeError);
        }
        return false;
    }
    return true;
}

QString safeFilePart(QString text)
{
    for (QChar& character : text) {
        if (!character.isLetterOrNumber() && character != QLatin1Char('_') && character != QLatin1Char('-'))
            character = QLatin1Char('_');
    }
    while (text.startsWith(QLatin1Char('_')))
        text.remove(0, 1);
    return text.isEmpty() ? QStringLiteral("project") : text;
}

QString formatExtension(MusEGui::AudacityExportFormat format)
{
    return format == MusEGui::AudacityExportFormat::Flac24
        ? QStringLiteral(".flac") : QStringLiteral(".wav");
}

QString uniqueWavePath(const QString& mediaDirectory, const QString& trackName,
                       qsizetype clipIndex, bool multipleClips,
                       MusEGui::AudacityExportFormat format)
{
    QString prefix = safeFilePart(trackName);
    if (multipleClips)
        prefix += QStringLiteral("_clip_%1").arg(clipIndex + 1);
    const QString extension = formatExtension(format);
    QString path = QDir(mediaDirectory).filePath(prefix + extension);
    int duplicate = 1;
    while (QFile::exists(path)) {
        path = QDir(mediaDirectory).filePath(prefix + QStringLiteral("_%1").arg(duplicate++) + extension);
    }
    return path;
}

bool exportClip(sqlite3* database, const ProjectClip* leftClip, const ProjectTrack* leftTrack,
                const ProjectClip* rightClip, const ProjectTrack* rightTrack,
                bool stereo, double projectTempo, int targetRate, const QString& path,
                MusEGui::AudacityExportFormat format, QString& errorMessage)
{
    const bool useLeft = leftClip && !leftClip->sequences.isEmpty();
    const ProjectClip* reference = useLeft ? leftClip : rightClip;
    const ProjectTrack* referenceTrack = useLeft ? leftTrack : rightTrack;
    if (!reference || !referenceTrack || referenceTrack->rate <= 0.0) {
        errorMessage = QObject::tr("An Audacity audio clip has no valid sample rate.");
        return false;
    }
    if (leftClip && !leftClip->sequences.isEmpty() && rightClip && !rightClip->sequences.isEmpty()
        && std::abs(leftTrack->rate - rightTrack->rate) > 0.001) {
        errorMessage = QObject::tr("The two channels of an Audacity stereo track have different sample rates.");
        return false;
    }

    std::vector<float> leftSamples;
    std::vector<float> rightSamples;
    if (leftClip && !leftClip->sequences.isEmpty()) {
        if (!loadTrimmedSequence(database, *leftClip, leftClip->sequences[0], leftTrack->rate, leftSamples, errorMessage))
            return false;
    }
    if (stereo) {
        if (rightClip && !rightClip->sequences.isEmpty()) {
            if (!loadTrimmedSequence(database, *rightClip, rightClip->sequences[0], rightTrack->rate, rightSamples, errorMessage))
                return false;
        } else if (leftClip && leftClip->sequences.size() > 1) {
            if (!loadTrimmedSequence(database, *leftClip, leftClip->sequences[1], leftTrack->rate, rightSamples, errorMessage))
                return false;
        }
    }

    const double stretch = effectiveStretchRatio(*reference, projectTempo);
    if (!std::isfinite(stretch) || stretch <= 0.0) {
        errorMessage = QObject::tr("An Audacity clip has an invalid stretch ratio.");
        return false;
    }
    return writeWaveFile(path, leftSamples, rightSamples, stereo ? 2 : 1,
                         static_cast<int>(std::llround(referenceTrack->rate)), targetRate,
                         stretch, format, errorMessage);
}

bool exportTrack(sqlite3* database, const ProjectTrack& leftTrack, const ProjectTrack* rightTrack,
                 double projectTempo, int targetRate, const QString& mediaDirectory,
                 qsizetype trackIndex,
                 MusEGui::AudacityImportedTrack& importedTrack, QStringList& createdFiles,
                 MusEGui::AudacityExportFormat format, int& completedClips, int totalClips,
                 const MusEGui::AudacityImportProgress& progress, QString& errorMessage)
{
    importedTrack.name = leftTrack.name.isEmpty()
        ? QObject::tr("Audacity Track %1").arg(trackIndex + 1) : leftTrack.name;
    importedTrack.muted = leftTrack.muted || (rightTrack && rightTrack->muted);
    bool embeddedStereo = false;
    for (const ProjectClip& clip : leftTrack.clips)
        embeddedStereo = embeddedStereo || clip.sequences.size() > 1;
    const bool stereo = rightTrack || embeddedStereo;

    const auto clips = clipPairsForTrack(leftTrack, rightTrack);
    qsizetype clipIndex = 0;
    for (const auto& clipPair : clips) {
        const ProjectClip* reference = clipPair.first;
        if (!reference || reference->sequences.isEmpty())
            reference = clipPair.second;
        if (!reference || reference->sequences.isEmpty()) {
            ++clipIndex;
            continue;
        }
        const QString path = uniqueWavePath(mediaDirectory, importedTrack.name, clipIndex,
                                            clips.size() > 1, format);
        if (!exportClip(database, clipPair.first, clipPair.first ? &leftTrack : nullptr,
                        clipPair.second, clipPair.second ? rightTrack : nullptr,
                        stereo, projectTempo, targetRate, path, format, errorMessage))
            return false;
        if (QFileInfo::exists(path)) {
            importedTrack.clips.push_back({path, reference->offset + reference->trimLeft});
            createdFiles.push_back(path);
        }
        ++completedClips;
        if (progress && !progress(completedClips, totalClips,
                                  QObject::tr("Extracting track %1, clip %2")
                                      .arg(trackIndex + 1).arg(clipIndex + 1))) {
            errorMessage = QObject::tr("Audacity project import was cancelled.");
            return false;
        }
        ++clipIndex;
    }
    return true;
}

} // namespace

bool MusEGui::isAudacityExportFormatSupported(AudacityExportFormat format, int sampleRate, int channels)
{
    if (sampleRate <= 0 || channels <= 0)
        return false;

    SF_INFO info{};
    info.samplerate = sampleRate;
    info.channels = channels;
    switch (format) {
    case AudacityExportFormat::WavFloat32:
        info.format = SF_FORMAT_WAV | SF_FORMAT_FLOAT;
        break;
    case AudacityExportFormat::WavPcm24:
        info.format = SF_FORMAT_WAV | SF_FORMAT_PCM_24;
        break;
    case AudacityExportFormat::Flac24:
        info.format = SF_FORMAT_FLAC | SF_FORMAT_PCM_24;
        break;
    }
    return sf_format_check(&info) == SF_TRUE;
}

bool MusEGui::inspectAudacityProject(const QString& projectFile, int sampleRate,
                                    AudacityProjectSummary& summary,
                                    QString& errorMessage)
{
    summary = {};
    errorMessage.clear();
    if (sampleRate <= 0) {
        errorMessage = QObject::tr("The current project has an invalid sample rate.");
        return false;
    }

    sqlite3* database = nullptr;
    ProjectDocument project;
    if (!readProjectDatabase(projectFile, database, project, errorMessage))
        return false;
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> ownedDatabase(database, sqlite3_close);

    QVector<bool> usedTracks(project.tracks.size(), false);
    for (qsizetype i = 0; i < project.tracks.size(); ++i) {
        if (usedTracks[i])
            continue;
        const ProjectTrack& track = project.tracks[i];
        const ProjectTrack* rightTrack = nullptr;
        if (isLinkedStereoPair(project.tracks, i)) {
            rightTrack = &project.tracks[i + 1];
            usedTracks[i + 1] = true;
        }
        usedTracks[i] = true;

        const bool muted = track.muted || (rightTrack && rightTrack->muted);
        if (summary.trackCount < std::numeric_limits<int>::max())
            ++summary.trackCount;
        if (muted && summary.mutedTrackCount < std::numeric_limits<int>::max())
            ++summary.mutedTrackCount;

        const int clips = audioClipCount(track, rightTrack);
        if (muted)
            summary.mutedClipCount = clips > std::numeric_limits<int>::max() - summary.mutedClipCount
                ? std::numeric_limits<int>::max() : summary.mutedClipCount + clips;
        else
            summary.clipCount = clips > std::numeric_limits<int>::max() - summary.clipCount
                ? std::numeric_limits<int>::max() : summary.clipCount + clips;

        const uint64_t bytes = estimatedUncompressedBytes(track, rightTrack, project.tempo, sampleRate);
        summary.uncompressedBytesWithMuted = addBytes(summary.uncompressedBytesWithMuted, bytes);
        if (!muted)
            summary.uncompressedBytes = addBytes(summary.uncompressedBytes, bytes);
    }
    return true;
}

bool MusEGui::extractAudacityProject(const QString& projectFile, int sampleRate,
                                     const QString& mediaDirectory,
                                     QVector<AudacityImportedTrack>& tracks,
                                     QString& errorMessage,
                                     bool includeMutedTracks,
                                     AudacityExportFormat format,
                                     AudacityImportProgress progress)
{
    tracks.clear();
    errorMessage.clear();
    if (sampleRate <= 0) {
        errorMessage = QObject::tr("The current project has an invalid sample rate.");
        return false;
    }

    sqlite3* database = nullptr;
    ProjectDocument project;
    if (!readProjectDatabase(projectFile, database, project, errorMessage))
        return false;
    std::unique_ptr<sqlite3, decltype(&sqlite3_close)> ownedDatabase(database, sqlite3_close);

    int totalClips = 0;
    QVector<bool> groupedTracks(project.tracks.size(), false);
    for (qsizetype i = 0; i < project.tracks.size(); ++i) {
        if (groupedTracks[i])
            continue;
        const ProjectTrack& track = project.tracks[i];
        const ProjectTrack* rightTrack = nullptr;
        if (isLinkedStereoPair(project.tracks, i)) {
            rightTrack = &project.tracks[i + 1];
            groupedTracks[i + 1] = true;
        }
        groupedTracks[i] = true;
        const bool muted = track.muted || (rightTrack && rightTrack->muted);
        if (!includeMutedTracks && muted)
            continue;
        const int count = audioClipCount(track, rightTrack);
        totalClips = count > std::numeric_limits<int>::max() - totalClips
            ? std::numeric_limits<int>::max() : totalClips + count;
    }

    if (!QDir().mkpath(mediaDirectory)) {
        errorMessage = QObject::tr("Cannot create the project audio directory: %1").arg(mediaDirectory);
        return false;
    }
    QStringList createdFiles;
    QVector<bool> usedTracks(project.tracks.size(), false);
    int completedClips = 0;

    for (qsizetype i = 0; i < project.tracks.size(); ++i) {
        if (usedTracks[i])
            continue;
        const ProjectTrack& track = project.tracks[i];
        const ProjectTrack* rightTrack = nullptr;
        if (isLinkedStereoPair(project.tracks, i)) {
            rightTrack = &project.tracks[i + 1];
            usedTracks[i + 1] = true;
        }
        usedTracks[i] = true;

        const bool muted = track.muted || (rightTrack && rightTrack->muted);
        if (!includeMutedTracks && muted)
            continue;

        AudacityImportedTrack importedTrack;
        if (!exportTrack(database, track, rightTrack, project.tempo, sampleRate,
                         mediaDirectory, i, importedTrack, createdFiles,
                         format, completedClips, totalClips, progress, errorMessage)) {
            for (const QString& file : createdFiles)
                QFile::remove(file);
            tracks.clear();
            return false;
        }
        tracks.push_back(std::move(importedTrack));
    }
    return true;
}