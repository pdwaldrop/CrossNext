#pragma once

#include <Client.h>

// A real host socket behind the Arduino Client interface. The simulator's own WiFi.h already
// claims the name WiFiClient, so SecureHttpClient.h in this folder maps the SDK's use of it here.
class SimTcpClient final : public Client {
 public:
  SimTcpClient() = default;
  ~SimTcpClient() override { stop(); }
  SimTcpClient(const SimTcpClient&) = delete;
  SimTcpClient& operator=(const SimTcpClient&) = delete;

  int connect(IPAddress ip, uint16_t port) override;
  int connect(const char* host, uint16_t port) override;
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* data, size_t size) override;
  int available() override;
  int read() override;
  int read(uint8_t* data, size_t size) override;
  int peek() override;
  void flush() override {}
  void stop() override;
  uint8_t connected() override;
  operator bool() override { return connected(); }
  void setConnectionTimeout(unsigned long ms) { connectTimeoutMs_ = ms; }

 private:
  int fd_ = -1;
  unsigned long connectTimeoutMs_ = 3000;
};
