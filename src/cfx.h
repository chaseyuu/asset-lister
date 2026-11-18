#pragma once

#include <functional>

// Export of a FiveM DLL, looked up by name at runtime. Never a static import: a renamed export
// would otherwise make the whole .asi refuse to load with no log at all.
void* cfxSymbol(const char* dll, const char* mangled);

// Subscribe to a FiveM fwEvent<> object (for example OnMainGameFrame). Taken from texoverride
// src/core/cfx.cpp, where the node layout is documented. Call from Setup only.
bool cfxConnect(void* fwEventObject, std::function<bool()> fn);
