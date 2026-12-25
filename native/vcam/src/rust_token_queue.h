#pragma once
#include <cstddef>
#include <cstdint>
#include <unknwn.h>
#include <wrl/client.h>

extern "C" {
void* idcam_queue_create(size_t capacity);
void idcam_queue_destroy(void* queue);
int32_t idcam_queue_push(void* queue, uintptr_t token);
int32_t idcam_queue_pop(void* queue, uintptr_t* token);
size_t idcam_queue_len(const void* queue);
size_t idcam_queue_capacity(const void* queue);
uint64_t idcam_queue_overflow(const void* queue);
size_t idcam_queue_high_water(const void* queue);
}

namespace idcam::mf {
// The Rust queue owns opaque values. COM reference ownership stays in this
// adapter, and all calls are serialized by the stream's existing mutex.
class RustTokenQueue
{
public:
    explicit RustTokenQueue(size_t capacity = 8) : queue_(idcam_queue_create(capacity)) {}
    ~RustTokenQueue() { Clear(); idcam_queue_destroy(queue_); }
    RustTokenQueue(const RustTokenQueue&) = delete;
    RustTokenQueue& operator=(const RustTokenQueue&) = delete;

    bool Push(Microsoft::WRL::ComPtr<IUnknown> token)
    {
        if (!idcam_queue_push(queue_, reinterpret_cast<uintptr_t>(token.Get()))) return false;
        token.Detach(); // The matching Pop or Clear releases this reference.
        return true;
    }
    bool Pop(Microsoft::WRL::ComPtr<IUnknown>& out)
    {
        uintptr_t value = 0;
        if (!idcam_queue_pop(queue_, &value)) return false;
        out.Attach(reinterpret_cast<IUnknown*>(value));
        return true;
    }
    bool Empty() const { return idcam_queue_len(queue_) == 0; }
    size_t Size() const { return idcam_queue_len(queue_); }
    size_t Capacity() const { return idcam_queue_capacity(queue_); }
    uint64_t Overflow() const { return idcam_queue_overflow(queue_); }
    size_t HighWater() const { return idcam_queue_high_water(queue_); }
    void Clear()
    {
        Microsoft::WRL::ComPtr<IUnknown> token;
        while (Pop(token)) token.Reset();
    }
private:
    void* queue_;
};
} // namespace idcam::mf
