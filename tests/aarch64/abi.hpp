#pragma once
#include "libzpaq/aarch64/runtime.hpp"
#include <array>

using AbiArgs = std::array<std::uintptr_t, 8>;
extern "C" int zpaq_test_abi(const libzpaq::a64::Byte* function, const std::uintptr_t* arguments,
                             std::uintptr_t* result);
