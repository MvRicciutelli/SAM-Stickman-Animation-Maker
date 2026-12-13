#include "avimjpeg.h"

#include <QBuffer>
#include <QtEndian>

namespace {
constexpr quint32 AVIF_HASINDEX = 0x10;   ///< avih flag: the file ends with an idx1 index
constexpr quint32 AVIIF_KEYFRAME = 0x10;  ///< idx1 flag: the chunk decodes on its own
constexpr quint64 AVI_SIZE_LIMIT = 0xFFFFFFFFull; ///< RIFF sizes are 32-bit
}

void MjpegAviWriter::WriteU32(quint32 value)
{
    const quint32 le = qToLittleEndian(value);
    out.write(reinterpret_cast<const char*>(&le), 4);
}

void MjpegAviWriter::WriteU16(quint16 value)
{
    const quint16 le = qToLittleEndian(value);
    out.write(reinterpret_cast<const char*>(&le), 2);
}

void MjpegAviWriter::WriteFourCC(const char *code)
{
    out.write(code, 4);
}

void MjpegAviWriter::PatchU32(qint64 offset, quint32 value)
{
    out.seek(offset);
    WriteU32(value);
    out.seek(out.size());
}

/**
 * @details Layout: RIFF 'AVI ' > LIST 'hdrl' (avih, LIST 'strl' (strh, strf)) > LIST 'movi'
 * (one '00dc' chunk per frame) > idx1. Everything that depends on the frame count is a zero
 * here and is patched by Close(), so frames can be streamed without knowing how many follow.
 */
bool MjpegAviWriter::Open(const QString &file, QSize size, int fps)
{
    error.clear();
    index.clear();
    largest_chunk = 0;
    frame_size = size;
    fps = qMax(1, fps);
    out.setFileName(file);
    if(!out.open(QIODevice::WriteOnly | QIODevice::Truncate)){
        error = "Cannot write " + file + ": " + out.errorString();
        return false;
    }
    const quint32 width = quint32(size.width());
    const quint32 height = quint32(size.height());

    WriteFourCC("RIFF");
    riff_size_pos = out.pos();
    WriteU32(0);
    WriteFourCC("AVI ");

    WriteFourCC("LIST");
    WriteU32(4 + (8 + 56) + (12 + (8 + 56) + (8 + 40))); // 'hdrl' + avih + strl list
    WriteFourCC("hdrl");

    WriteFourCC("avih");
    WriteU32(56);
    WriteU32(quint32(1000000 / fps)); // dwMicroSecPerFrame
    WriteU32(0);                      // dwMaxBytesPerSec
    WriteU32(0);                      // dwPaddingGranularity
    WriteU32(AVIF_HASINDEX);          // dwFlags
    total_frames_pos = out.pos();
    WriteU32(0);                      // dwTotalFrames
    WriteU32(0);                      // dwInitialFrames
    WriteU32(1);                      // dwStreams
    avih_buffer_pos = out.pos();
    WriteU32(0);                      // dwSuggestedBufferSize
    WriteU32(width);
    WriteU32(height);
    for(int i = 0; i < 4; i++)
        WriteU32(0);                  // dwReserved

    WriteFourCC("LIST");
    WriteU32(4 + (8 + 56) + (8 + 40));
    WriteFourCC("strl");

    WriteFourCC("strh");
    WriteU32(56);
    WriteFourCC("vids");
    WriteFourCC("MJPG");
    WriteU32(0);                      // dwFlags
    WriteU16(0);                      // wPriority
    WriteU16(0);                      // wLanguage
    WriteU32(0);                      // dwInitialFrames
    WriteU32(1);                      // dwScale
    WriteU32(quint32(fps));           // dwRate: fps = dwRate / dwScale
    WriteU32(0);                      // dwStart
    strh_length_pos = out.pos();
    WriteU32(0);                      // dwLength (frames)
    strh_buffer_pos = out.pos();
    WriteU32(0);                      // dwSuggestedBufferSize
    WriteU32(0xFFFFFFFF);             // dwQuality: default
    WriteU32(0);                      // dwSampleSize: varies per frame
    WriteU16(0);                      // rcFrame left, top, right, bottom
    WriteU16(0);
    WriteU16(quint16(width));
    WriteU16(quint16(height));

    WriteFourCC("strf");
    WriteU32(40);                     // BITMAPINFOHEADER
    WriteU32(40);                     // biSize
    WriteU32(width);
    WriteU32(height);
    WriteU16(1);                      // biPlanes
    WriteU16(24);                     // biBitCount
    WriteFourCC("MJPG");              // biCompression
    WriteU32(width * height * 3);     // biSizeImage
    WriteU32(0);                      // biXPelsPerMeter
    WriteU32(0);                      // biYPelsPerMeter
    WriteU32(0);                      // biClrUsed
    WriteU32(0);                      // biClrImportant

    WriteFourCC("LIST");
    movi_size_pos = out.pos();
    WriteU32(0);
    movi_start = out.pos();
    WriteFourCC("movi");

    if(out.error() != QFileDevice::NoError){
        error = "Cannot write " + file + ": " + out.errorString();
        out.close();
        return false;
    }
    return true;
}

/**
 * @details The JPEG is encoded in memory first, so the 4 GiB check knows the chunk size
 * before anything is written: a refused frame leaves a file Close() can still finish.
 */
bool MjpegAviWriter::AddFrame(const QImage &frame, int quality)
{
    if(!out.isOpen()){
        error = "The AVI file is not open";
        return false;
    }
    if(frame.size() != frame_size){
        error = "A frame does not have the video's size";
        return false;
    }
    QByteArray jpeg;
    QBuffer buffer(&jpeg);
    buffer.open(QIODevice::WriteOnly);
    if(!frame.convertToFormat(QImage::Format_RGB32).save(&buffer, "JPG", qBound(1, quality, 100))){
        error = "Cannot encode JPEG: Qt's JPEG image plugin (imageformats/qjpeg) is missing";
        return false;
    }
    const quint32 padded = quint32(jpeg.size() + (jpeg.size() & 1));
    // ponytail: AVI 1.0 stops at 4 GiB (32-bit RIFF sizes); OpenDML (RIFF 'AVIX' extensions) if longer videos matter
    const quint64 after = quint64(out.pos()) + 8 + padded + 8 + quint64(index.count() + 1) * 16;
    if(after > AVI_SIZE_LIMIT){
        error = "The video would exceed the 4 GB AVI limit: lower the quality or the size, or export fewer frames";
        return false;
    }
    index.append(qMakePair(quint32(out.pos() - movi_start), quint32(jpeg.size())));
    WriteFourCC("00dc");
    WriteU32(quint32(jpeg.size()));
    out.write(jpeg);
    if(jpeg.size() & 1)
        out.write("\0", 1); // chunks are word-aligned
    largest_chunk = qMax(largest_chunk, quint32(jpeg.size()));
    if(out.error() != QFileDevice::NoError){
        error = "Cannot write the video: " + out.errorString();
        return false;
    }
    return true;
}

/**
 * @details The idx1 offsets point at each chunk header, counted from the 'movi' code: the
 * convention every reader accepts.
 */
bool MjpegAviWriter::Close()
{
    if(!out.isOpen()){
        if(error.isEmpty())
            error = "The AVI file is not open";
        return false;
    }
    const qint64 movi_end = out.pos();
    WriteFourCC("idx1");
    WriteU32(quint32(index.count() * 16));
    for(const QPair<quint32, quint32> &entry : index){
        WriteFourCC("00dc");
        WriteU32(AVIIF_KEYFRAME);
        WriteU32(entry.first);
        WriteU32(entry.second);
    }
    PatchU32(movi_size_pos, quint32(movi_end - movi_start));
    PatchU32(riff_size_pos, quint32(out.size() - 8));
    PatchU32(total_frames_pos, quint32(index.count()));
    PatchU32(strh_length_pos, quint32(index.count()));
    PatchU32(avih_buffer_pos, largest_chunk + 8);
    PatchU32(strh_buffer_pos, largest_chunk + 8);
    const bool ok = out.error() == QFileDevice::NoError;
    if(!ok)
        error = "Cannot write the video: " + out.errorString();
    out.close();
    return ok;
}
