#pragma once
#include "support.hpp"
namespace of_std = of_support;
namespace furniture {
// Install sets up the hooks. The entry point switches them on once the whole set is ready.
bool Install();
void Remove();
unsigned Factory();
bool IsTown();
bool IsTownManager(const void* manager);
} // namespace furniture
