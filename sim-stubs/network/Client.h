#pragma once

#include <Arduino.h>
#include <Stream.h>
#include <WiFi.h>

class Client : public Stream {
 public:
  using Print::write;
  virtual int connect(IPAddress ip, uint16_t port) = 0;
  virtual int connect(const char* host, uint16_t port) = 0;
  size_t write(uint8_t byte) override = 0;
  size_t write(const uint8_t* data, size_t size) override = 0;
  int read() override = 0;
  virtual int read(uint8_t* data, size_t size) = 0;
  virtual void stop() = 0;
  virtual uint8_t connected() = 0;
  virtual operator bool() = 0;
  void setTimeout(unsigned long ms) { timeoutMs_ = ms; }
  unsigned long getTimeout() const { return timeoutMs_; }

 private:
  unsigned long timeoutMs_ = 1000;
};
