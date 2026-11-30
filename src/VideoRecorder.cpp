#include "pch.h"
#include "VideoRecorder.h"

bool VideoRecorder::TryStart(const fs::path& path, const GUID& codec, UINT bitrate)
{
    ComPtr<IMFAttributes> attrs;
    MFCreateAttributes(&attrs, 2);
    attrs->SetUINT32(MF_READWRITE_ENABLE_HARDWARE_TRANSFORMS, TRUE);
    attrs->SetUINT32(MF_SINK_WRITER_DISABLE_THROTTLING, TRUE);

    ComPtr<IMFSinkWriter> writer;
    if (FAILED(MFCreateSinkWriterFromURL(path.c_str(), nullptr, attrs.Get(), &writer)))
        return false;

    ComPtr<IMFMediaType> outType;
    MFCreateMediaType(&outType);
    outType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    outType->SetGUID(MF_MT_SUBTYPE, codec);
    outType->SetUINT32(MF_MT_AVG_BITRATE, bitrate);
    outType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    MFSetAttributeSize(outType.Get(), MF_MT_FRAME_SIZE, m_width, m_height);
    MFSetAttributeRatio(outType.Get(), MF_MT_FRAME_RATE, m_fps, 1);
    MFSetAttributeRatio(outType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    DWORD stream = 0;
    if (FAILED(writer->AddStream(outType.Get(), &stream)))
        return false;

    // Frames are supplied as NV12, which every Windows video encoder accepts directly (and which, unlike RGB,
    // has no top-down/bottom-up ambiguity).
    ComPtr<IMFMediaType> inType;
    MFCreateMediaType(&inType);
    inType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    inType->SetGUID(MF_MT_SUBTYPE, MFVideoFormat_NV12);
    inType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);
    inType->SetUINT32(MF_MT_DEFAULT_STRIDE, m_width);
    MFSetAttributeSize(inType.Get(), MF_MT_FRAME_SIZE, m_width, m_height);
    MFSetAttributeRatio(inType.Get(), MF_MT_FRAME_RATE, m_fps, 1);
    MFSetAttributeRatio(inType.Get(), MF_MT_PIXEL_ASPECT_RATIO, 1, 1);
    if (FAILED(writer->SetInputMediaType(stream, inType.Get(), nullptr)))
        return false;
    if (FAILED(writer->BeginWriting()))
        return false;
    m_writer = writer;
    m_stream = stream;
    m_path = path;
    return true;
}

bool VideoRecorder::Start(const fs::path& basePath, UINT width, UINT height, UINT fps)
{
    Finish();
    m_width = width & ~1u;
    m_height = height & ~1u;
    m_fps = std::max(1u, fps);
    m_frame = 0;
    std::error_code ec;
    fs::create_directories(basePath.parent_path(), ec);

    UINT bitrate = static_cast<UINT>(std::clamp(static_cast<double>(m_width) * m_height * m_fps * 0.12, 2.0e6, 60.0e6));
    struct Option
    {
        GUID codec;
        const wchar_t* ext;
        const wchar_t* name;
    };
    const Option options[] = {
        { MFVideoFormat_HEVC, L".mp4", L"H.265" },
        { MFVideoFormat_H264, L".mp4", L"H.264" },
        { MFVideoFormat_MPEG2, L".mpg", L"MPEG-2" },
        { MFVideoFormat_WMV3, L".wmv", L"WMV" },
    };
    for (const auto& o : options)
    {
        fs::path p = basePath;
        p += o.ext;
        if (TryStart(p, o.codec, bitrate))
        {
            m_codecName = o.name;
            return true;
        }
        DeleteFileW(p.c_str()); // remove any empty file left by a failed attempt
    }
    return false;
}

static inline uint8_t ClampByte(int v) { return static_cast<uint8_t>(v < 0 ? 0 : (v > 255 ? 255 : v)); }

bool VideoRecorder::WriteFrame(const uint8_t* bgra, UINT srcWidth, UINT srcHeight)
{
    if (!m_writer || srcWidth < m_width || srcHeight < m_height)
        return false; // the window was resized smaller while recording
    const UINT w = m_width, h = m_height;
    const size_t ySize = static_cast<size_t>(w) * h;
    m_nv12.resize(ySize + ySize / 2);
    uint8_t* yPlane = m_nv12.data();
    uint8_t* uvPlane = m_nv12.data() + ySize;
    const size_t srcPitch = static_cast<size_t>(srcWidth) * 4;

    // BT.709 limited range RGB -> YUV, 2x2 chroma subsampling.
    for (UINT y = 0; y < h; y += 2)
    {
        const uint8_t* r0 = bgra + std::min(y, srcHeight - 1) * srcPitch;
        const uint8_t* r1 = bgra + std::min(y + 1, srcHeight - 1) * srcPitch;
        uint8_t* y0 = yPlane + static_cast<size_t>(y) * w;
        uint8_t* y1 = y0 + w;
        uint8_t* uv = uvPlane + static_cast<size_t>(y / 2) * w;
        for (UINT x = 0; x < w; x += 2)
        {
            int sumR = 0, sumG = 0, sumB = 0;
            const uint8_t* px[4] = { r0 + x * 4, r0 + (x + 1) * 4, r1 + x * 4, r1 + (x + 1) * 4 };
            uint8_t* out[4] = { y0 + x, y0 + x + 1, y1 + x, y1 + x + 1 };
            for (int i = 0; i < 4; ++i)
            {
                int b = px[i][0], g = px[i][1], r = px[i][2];
                *out[i] = ClampByte(((47 * r + 157 * g + 16 * b + 128) >> 8) + 16);
                sumR += r;
                sumG += g;
                sumB += b;
            }
            int r = sumR / 4, g = sumG / 4, b = sumB / 4;
            uv[x] = ClampByte(((-26 * r - 87 * g + 112 * b + 128) >> 8) + 128);
            uv[x + 1] = ClampByte(((112 * r - 102 * g - 10 * b + 128) >> 8) + 128);
        }
    }

    ComPtr<IMFMediaBuffer> buffer;
    if (FAILED(MFCreateMemoryBuffer(static_cast<DWORD>(m_nv12.size()), &buffer)))
        return false;
    BYTE* dst = nullptr;
    buffer->Lock(&dst, nullptr, nullptr);
    memcpy(dst, m_nv12.data(), m_nv12.size());
    buffer->Unlock();
    buffer->SetCurrentLength(static_cast<DWORD>(m_nv12.size()));

    ComPtr<IMFSample> sample;
    MFCreateSample(&sample);
    sample->AddBuffer(buffer.Get());
    const LONGLONG duration = 10'000'000LL / m_fps;
    sample->SetSampleTime(static_cast<LONGLONG>(m_frame) * duration);
    sample->SetSampleDuration(duration);
    if (FAILED(m_writer->WriteSample(m_stream, sample.Get())))
        return false;
    ++m_frame;
    return true;
}

void VideoRecorder::Finish()
{
    if (m_writer)
    {
        m_writer->Finalize();
        m_writer.Reset();
    }
}
