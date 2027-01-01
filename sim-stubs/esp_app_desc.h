#pragma once

#include <cstddef>
#include <cstdio>

inline int esp_app_get_elf_sha256(char* out, size_t size) { return std::snprintf(out, size, "sim"); }
