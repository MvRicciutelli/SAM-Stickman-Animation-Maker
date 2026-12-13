#ifndef AVIMJPEG_H
#define AVIMJPEG_H

#include <QFile>
#include <QImage>
#include <QList>
#include <QSize>
#include <QString>

/**
 * @brief Writes a Motion-JPEG .avi one frame at a time, with no external encoder.
 *
 * Every frame becomes a JPEG (Qt's own JPEG image plugin) stored as one keyframe chunk of
 * an AVI 1.0 file. Windows (Media Foundation), VLC, mpv, GStreamer players and video
 * editors play it. Frames are streamed to disk, never held in memory: only each chunk's
 * offset and size are kept, for the index written by Close().
 *
 * Used by ImageExport::run() in AVI mode, on the render thread.
 */
class MjpegAviWriter
{
public:
    /**
     * @brief Creates the file and writes the headers, with sizes and frame counts left as
     *        placeholders that Close() patches.
     * @param file destination .avi (overwritten).
     * @param size pixel size every frame must have.
     * @param fps frames per second (at least 1).
     * @return false, with `error` set, when the file cannot be created.
     */
    bool Open(const QString &file, QSize size, int fps);

    /**
     * @brief Encodes one frame to JPEG and appends it as a keyframe.
     * @param frame the frame; must be `size` as given to Open(). Alpha is dropped.
     * @param quality JPEG quality, 1 (smallest) to 100 (best).
     * @return false, with `error` set, on an encoding or write failure, or when the file
     *         would grow past the 4 GiB AVI 1.0 limit.
     */
    bool AddFrame(const QImage &frame, int quality);

    /**
     * @brief Writes the index and patches the sizes and frame counts, then closes the file.
     * @return false, with `error` set, on a write failure.
     */
    bool Close();

    QString error; ///< why the last call failed; empty while everything succeeds

private:
    /**
     * @brief Writes a 32-bit little-endian value at the current position.
     * @param value the value to write.
     */
    void WriteU32(quint32 value);

    /**
     * @brief Writes a 16-bit little-endian value at the current position.
     * @param value the value to write.
     */
    void WriteU16(quint16 value);

    /**
     * @brief Writes a four-character code (e.g. "RIFF") at the current position.
     * @param code exactly four ASCII characters.
     */
    void WriteFourCC(const char *code);

    /**
     * @brief Overwrites the 32-bit value at `offset`, then returns to the end of the file.
     * @param offset byte position of the value.
     * @param value the new value.
     */
    void PatchU32(qint64 offset, quint32 value);

    QFile out;                   ///< the .avi being written
    QSize frame_size;            ///< size every frame must have
    qint64 riff_size_pos = 0;    ///< where the RIFF chunk size sits
    qint64 total_frames_pos = 0; ///< avih dwTotalFrames
    qint64 avih_buffer_pos = 0;  ///< avih dwSuggestedBufferSize
    qint64 strh_length_pos = 0;  ///< strh dwLength
    qint64 strh_buffer_pos = 0;  ///< strh dwSuggestedBufferSize
    qint64 movi_size_pos = 0;    ///< where the movi LIST size sits
    qint64 movi_start = 0;       ///< position of the 'movi' code: idx1 offsets count from here
    quint32 largest_chunk = 0;   ///< biggest JPEG so far, for the suggested buffer sizes
    QList<QPair<quint32, quint32>> index; ///< per frame, chunk offset from movi_start and JPEG size
};

#endif // AVIMJPEG_H
