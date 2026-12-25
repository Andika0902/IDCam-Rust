// Antrean token RequestSample yang dibatasi. Murni (tanpa Windows API) agar perilakunya dapat diuji dengan g++.
//
// Kontrak Media Foundation untuk model pull: setiap IMFMediaStream::RequestSample(token) harus dijawab dengan satu MEMediaSample yang membawa token itu.
// Klien yang sehat hanya menahan beberapa permintaan sekaligus (kedalaman antrean tiap klien kecil). Antrean tak terbatas berarti klien yang rusak atau
// memanggil RequestSample jauh lebih cepat daripada kecepatan frame membuat memori dan keterlambatan tumbuh tanpa batas. Karena itu:
//   - Token TIDAK pernah dibuang diam-diam. Bila antrean penuh, Push() ditolak dan pemanggil mengembalikan kegagalan ke klien (backpressure terlihat).
//   - Urutan FIFO dipertahankan (token terlama dijawab lebih dulu), sehingga kontrak token-per-sampel tetap terpenuhi untuk semua yang diterima.
//   - Shutdown/Stop memanggil Clear(); pemanggil bertanggung jawab melepas objek token yang dikembalikan (ComPtr melepas otomatis).
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <utility>

namespace idcam::mf {

/// Batas token tertunda. Jauh di atas kedalaman permintaan klien normal (Frame Server/Kamera Windows/Chrome: <= beberapa), tetapi cukup kecil untuk
/// menjaga keterlambatan terburuk: 8 token pada 60 FPS = 133 ms.
inline constexpr size_t kMaxPendingTokens = 8;

template <typename T>
class TokenQueue
{
public:
    explicit TokenQueue(size_t capacity = kMaxPendingTokens) : capacity_(capacity == 0 ? 1 : capacity) {}

    /// False bila antrean penuh (token tidak diterima; pemanggil menolak RequestSample).
    bool Push(T token)
    {
        if (items_.size() >= capacity_)
        {
            overflow_++;
            return false;
        }
        items_.push_back(std::move(token));
        if (items_.size() > highWater_) highWater_ = items_.size();
        return true;
    }

    bool Pop(T& out)
    {
        if (items_.empty()) return false;
        out = std::move(items_.front());
        items_.pop_front();
        return true;
    }

    bool Empty() const { return items_.empty(); }
    size_t Size() const { return items_.size(); }
    size_t Capacity() const { return capacity_; }
    uint64_t Overflow() const { return overflow_; }
    size_t HighWater() const { return highWater_; }
    void Clear() { items_.clear(); }

private:
    std::deque<T> items_;
    size_t capacity_;
    uint64_t overflow_ = 0;
    size_t highWater_ = 0;
};

}  // namespace idcam::mf
