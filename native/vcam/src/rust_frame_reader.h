#pragma once
#include <cstddef>
#include <cstdint>
#include <vector>

extern "C" {
void* idcam_reader_attach(const uint8_t* base, size_t size);
void idcam_reader_free(void* reader);
int32_t idcam_reader_healthy(const void* reader, uint32_t now);
int32_t idcam_reader_alive(const void* reader, uint32_t now);
uint32_t idcam_reader_counter(const void* reader);
int32_t idcam_reader_age(const void* reader, uint32_t now, uint32_t* age);
uint32_t idcam_reader_threshold(uint32_t fps);
uint32_t idcam_reader_stale_threshold(const void* reader);
struct IdcamFrameInfo { uint32_t width, height; size_t bytes; };
int32_t idcam_reader_read(void* reader, uint8_t* dst, size_t size, IdcamFrameInfo* info);
}

namespace idcam {
// The mapping is owned by FrameSource or MappingFeed. Detach before unmapping.
class FrameReader
{
public:
    enum class Result { NoFrame, Unchanged, Updated, Torn };
    FrameReader() = default;
    FrameReader(const FrameReader&) = delete;
    FrameReader& operator=(const FrameReader&) = delete;
    ~FrameReader() { Detach(); }

    bool Attach(const uint8_t* base, size_t size)
    {
        Detach();
        reader_ = idcam_reader_attach(base, size);
        return reader_ != nullptr;
    }
    void Detach()
    {
        idcam_reader_free(reader_);
        reader_ = nullptr;
    }
    bool IsAttached() const { return reader_ != nullptr; }
    bool WriterAlive(uint32_t now) const { return idcam_reader_alive(reader_, now) != 0; }
    bool Healthy(uint32_t now) const { return idcam_reader_healthy(reader_, now) != 0; }
    uint32_t LatestFrameCounter() const { return idcam_reader_counter(reader_); }
    static uint32_t StaleThresholdMs(uint32_t fps) { return idcam_reader_threshold(fps); }
    bool LatestFrameAgeMs(uint32_t now, uint32_t& age) const
    {
        age = 0;
        return idcam_reader_age(reader_, now, &age) != 0;
    }
    bool LatestFrameStale(uint32_t now) const
    {
        uint32_t age = 0;
        return LatestFrameAgeMs(now, age) && age > idcam_reader_stale_threshold(reader_);
    }
    Result Read(std::vector<uint8_t>& dst, int& width, int& height)
    {
        IdcamFrameInfo info{};
        int32_t result = idcam_reader_read(reader_, dst.data(), dst.size(), &info);
        if (result == 4) {
            dst.resize(info.bytes);
            result = idcam_reader_read(reader_, dst.data(), dst.size(), &info);
        }
        if (result == 2) {
            dst.resize(info.bytes);
            width = static_cast<int>(info.width);
            height = static_cast<int>(info.height);
        }
        switch (result) {
        case 1: return Result::Unchanged;
        case 2: return Result::Updated;
        case 3: return Result::Torn;
        default: return Result::NoFrame;
        }
    }
private:
    void* reader_ = nullptr;
};
} // namespace idcam
