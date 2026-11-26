#pragma once

#include <memory>
#include <stdexcept>
#include <string>

#include <windows.h>
#include <ole2.h>

namespace desktop_detail {

inline void check(HRESULT hr, const char* action) {
    if (FAILED(hr)) {
        throw std::runtime_error(std::string(action) + " failed (HRESULT " + std::to_string(hr) + ").");
    }
}

class Apartment {
public:
    Apartment() { check(CoInitializeEx(nullptr, COINIT_MULTITHREADED), "CoInitializeEx"); }
    ~Apartment() { CoUninitialize(); }
};

template <class T>
class ComPtr {
public:
    ComPtr() = default;
    ComPtr(ComPtr&&) noexcept = default;
    ComPtr& operator=(ComPtr&&) noexcept = default;
    T* operator->() const { return pointer_.get(); }
    explicit operator bool() const { return static_cast<bool>(pointer_); }
    T* get() const { return pointer_.get(); }
    void attach(T* raw) { pointer_.reset(raw); }

private:
    struct Release {
        void operator()(T* ptr) const { ptr->Release(); }
    };
    std::unique_ptr<T, Release> pointer_;
};

template <class T>
ComPtr<T> create_com(REFCLSID clsid) {
    T* ptr = nullptr;
    check(CoCreateInstance(clsid, nullptr, CLSCTX_INPROC_SERVER, __uuidof(T),
                           reinterpret_cast<void**>(&ptr)), "CoCreateInstance");
    ComPtr<T> result;
    result.attach(ptr);
    return result;
}

}  // namespace desktop_detail
