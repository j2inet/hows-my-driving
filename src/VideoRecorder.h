// Encodes captured frames to a video file with the Media Foundation sink writer.
// Tries H.265/HEVC (.mp4), then H.264 (.mp4), then MPEG-2 (.mpg), then WMV (.wmv) as a last resort.
#pragma once
#include "pch.h"

class VideoRecorder
{
public:
    ~VideoRecorder() { Finish(); }

    // basePath is the full path without extension. Width and height are rounded down to even numbers.
    bool Start(const fs::path& basePath, UINT width, UINT height, UINT fps);
    // bgra: top-down rows of width*4 bytes, sized to the dimensions passed to Start (larger frames are cropped).
    bool WriteFrame(const uint8_t* bgra, UINT srcWidth, UINT srcHeight);
    void Finish();

    bool IsRecording() const { return m_writer != nullptr; }
    const fs::path& OutputPath() const { return m_path; }
    const wchar_t* CodecName() const { return m_codecName; }
    double SecondsRecorded() const { return static_cast<double>(m_frame) / m_fps; }

private:
    bool TryStart(const fs::path& path, const GUID& codec, UINT bitrate);

    ComPtr<IMFSinkWriter> m_writer;
    DWORD m_stream = 0;
    UINT m_width = 0, m_height = 0, m_fps = 30;
    uint64_t m_frame = 0;
    fs::path m_path;
    const wchar_t* m_codecName = L"";
    std::vector<uint8_t> m_nv12;
};
