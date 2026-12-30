#pragma once

#include <ArduinoJson.h>
#include <HalMemory.h>

namespace bookorbit {

class PsramJsonAllocator final : public ArduinoJson::Allocator {
 public:
  void* allocate(size_t size) override { return HalMemory::allocatePsram(size).release(); }
  void deallocate(void* p) override { HalMemory::PsramDeleter{}(static_cast<uint8_t*>(p)); }
  void* reallocate(void* p, size_t size) override { return HalMemory::reallocatePsram(p, size); }
};

}  // namespace bookorbit
