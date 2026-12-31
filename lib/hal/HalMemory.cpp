#include "HalMemory.h"

#include <esp_heap_caps.h>

#include <cstdint>

#ifdef CONFIG_SPIRAM_USE_MALLOC
#include <atomic>
#endif

namespace {
HalMemory::HeapStats readHeapStats(uint32_t capabilities) {
  return {heap_caps_get_free_size(capabilities), heap_caps_get_total_size(capabilities),
          heap_caps_get_minimum_free_size(capabilities), heap_caps_get_largest_free_block(capabilities)};
}
}  // namespace

HalMemory::HeapStats HalMemory::getDefaultHeap() { return readHeapStats(MALLOC_CAP_DEFAULT); }

HalMemory::HeapStats HalMemory::getInternalHeap() { return readHeapStats(MALLOC_CAP_INTERNAL); }

HalMemory::HeapStats HalMemory::getPsramHeap() { return readHeapStats(MALLOC_CAP_SPIRAM); }

void HalMemory::PsramDeleter::operator()(uint8_t* buffer) const { heap_caps_free(buffer); }

HalMemory::PsramBuffer HalMemory::allocatePsram(size_t bytes) {
  // Capability allocation is required to keep image caches out of internal RAM;
  // the owning handle releases this block through the matching heap API.
  return PsramBuffer(static_cast<uint8_t*>(heap_caps_malloc(bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)));
}

void* HalMemory::reallocatePsram(void* buffer, size_t bytes) {
  return heap_caps_realloc(buffer, bytes, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
}

#ifdef CONFIG_SPIRAM_USE_MALLOC
static std::atomic<int> psramScopes{0};

HalMemory::PreferPsram::PreferPsram() {
  constexpr size_t SMALLEST = 128;
  if (psramScopes++ == 0 && getPsramHeap().totalBytes) heap_caps_malloc_extmem_enable(SMALLEST);
}

HalMemory::PreferPsram::~PreferPsram() {
  if (--psramScopes == 0 && getPsramHeap().totalBytes)
    heap_caps_malloc_extmem_enable(CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL);
}
#else
HalMemory::PreferPsram::PreferPsram() {}
HalMemory::PreferPsram::~PreferPsram() {}
#endif
