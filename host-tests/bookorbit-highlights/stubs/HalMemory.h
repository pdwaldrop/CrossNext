#pragma once

#include <cstdint>
#include <cstdlib>
#include <memory>

class HalMemory {
 public:
  struct PsramDeleter {
    void operator()(uint8_t* buffer) const { std::free(buffer); }
  };
  using PsramBuffer = std::unique_ptr<uint8_t[], PsramDeleter>;
  static PsramBuffer allocatePsram(size_t size) { return PsramBuffer(static_cast<uint8_t*>(std::malloc(size))); }
  static void* reallocatePsram(void* buffer, size_t size) { return std::realloc(buffer, size); }
};
