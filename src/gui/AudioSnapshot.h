#pragma once
#include <atomic>
#include <memory>

namespace qianzou {
#if defined(__cpp_lib_atomic_shared_ptr)
template<class T> using AudioSnapshot = std::atomic<std::shared_ptr<const T>>;
#else
// Older Apple libc++ implements only the shared_ptr atomic free functions.
template<class T> class AudioSnapshot {
  public:
    std::shared_ptr<const T> load() const { return std::atomic_load(&pointer); }
    void store(std::shared_ptr<const T> value) { std::atomic_store(&pointer, std::move(value)); }
  private:
    std::shared_ptr<const T> pointer;
};
#endif
}
