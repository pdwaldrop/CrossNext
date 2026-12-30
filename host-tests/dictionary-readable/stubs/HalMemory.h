#pragma once
#include <Arduino.h>

#include <cstdint>
#include <memory>
struct HalMemory {
  struct HeapStats {
    size_t largestBlockBytes;
  };
  using PsramBuffer = std::unique_ptr<uint8_t[]>;
  static PsramBuffer allocatePsram(size_t bytes) { return std::make_unique<uint8_t[]>(bytes); }
  static HeapStats getDefaultHeap() { return {ESP.bytes}; }
};
