#pragma once
#ifdef _WIN32
#include <wrl/client.h>

namespace meridian {
using Microsoft::WRL::ComPtr;
}
#else
#include <unknwn.h>
#include <cstddef>
#include <utility>

namespace meridian {
// DXVK Native exposes the COM interfaces without the Windows Runtime Library.
// Own exactly one reference. Writable out parameters replace that reference.
template <class T> class ComPtr {
    T* ptr_ = nullptr;

  public:
    ComPtr() = default;
    ComPtr(T* p) noexcept : ptr_(p) {
        if (ptr_)
            ptr_->AddRef();
    }
    ComPtr(const ComPtr& other) noexcept : ComPtr(other.ptr_) {}
    ComPtr(ComPtr&& other) noexcept : ptr_(std::exchange(other.ptr_, nullptr)) {}
    ComPtr& operator=(ComPtr other) noexcept {
        std::swap(ptr_, other.ptr_);
        return *this;
    }
    ~ComPtr() { Reset(); }
    void Reset() noexcept {
        if (T* old = std::exchange(ptr_, nullptr))
            old->Release();
    }
    T* Get() const noexcept { return ptr_; }
    T* operator->() const noexcept { return ptr_; }
    explicit operator bool() const noexcept { return ptr_ != nullptr; }
    bool operator==(std::nullptr_t) const noexcept { return ptr_ == nullptr; }
    T* const* GetAddressOf() const noexcept { return &ptr_; }
    T** GetAddressOf() noexcept { return &ptr_; }
    T** ReleaseAndGetAddressOf() noexcept {
        Reset();
        return &ptr_;
    }
    T** operator&() noexcept { return ReleaseAndGetAddressOf(); }
    template <class U> HRESULT As(U** out) const noexcept {
        if (!ptr_)
            return E_NOINTERFACE;
        return ptr_->QueryInterface(__uuidof(U), reinterpret_cast<void**>(out));
    }
};
} // namespace meridian
#endif
