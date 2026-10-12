#pragma once
#include <cstdint>
#include <cstring>
#include <span>
#include <Windows.h>

namespace dg::native {
inline bool plausible(std::uintptr_t address) noexcept {
    return address>=0x10000 && address<0x00007fffffffffff;
}
inline bool copy(const void* source,void* destination,std::size_t bytes) noexcept {
    const auto address=reinterpret_cast<std::uintptr_t>(source);
    if (!plausible(address) || bytes>0x00007fffffffffff-address) return false;
    __try {std::memcpy(destination,source,bytes); return true;}
    __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
template<class T> bool read(std::uintptr_t address,T& value) noexcept {
    return copy(reinterpret_cast<const void*>(address),&value,sizeof(value));
}
template<class T> bool read(const void* base,std::size_t offset,T& value) noexcept {
    return read(reinterpret_cast<std::uintptr_t>(base)+offset,value);
}
template<class T> bool write(void* base,std::size_t offset,const T& value) noexcept {
    const auto address=reinterpret_cast<std::uintptr_t>(base)+offset;
    if (!plausible(address) || sizeof(T)>0x00007fffffffffff-address) return false;
    __try {std::memcpy(reinterpret_cast<void*>(address),&value,sizeof(value)); return true;}
    __except(EXCEPTION_EXECUTE_HANDLER) {return false;}
}
}
