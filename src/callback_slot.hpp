#pragma once
#include "runtime_callable.hpp"
#include "runtime_support.hpp"
#include <cstring>
#include <limits>

namespace wingflight::runtime {
// For known vtable slots only. The live chain can include a DLL or an executable relay.
template<class Result,class... Args>
std::uintptr_t checkedSlot(std::uintptr_t table,std::size_t index,Result (*replacement)(Args...)){
    if(!table||index>(std::numeric_limits<std::uintptr_t>::max()-table)/sizeof(std::uintptr_t))return 0;
    const auto address=reinterpret_cast<const void*>(table+index*sizeof(std::uintptr_t));
    std::uintptr_t target{};
    if(!runtimeReadable(address,sizeof(target)))return 0;
    std::memcpy(&target,address,sizeof(target));
    return target!=reinterpret_cast<std::uintptr_t>(replacement)&&executableMemory(target)?target:0;
}
}
