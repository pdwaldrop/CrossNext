#include <SecureHttpClient.h>
#include <fcntl.h>
#include <netdb.h>
#include <poll.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

#include <cerrno>
#include <cstdio>
#include <cstdlib>
#include <string>

int SimTcpClient::connect(IPAddress ip, const uint16_t port) { return connect(ip.toString().c_str(), port); }

int SimTcpClient::connect(const char* host, const uint16_t port) {
  stop();
  addrinfo hints{}, *found = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  if (!host || getaddrinfo(host, std::to_string(port).c_str(), &hints, &found) != 0) return 0;
  const int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  bool open = false;
  if (fd >= 0) {
    fcntl(fd, F_SETFL, O_NONBLOCK);
    open = ::connect(fd, found->ai_addr, found->ai_addrlen) == 0;
    if (!open && errno == EINPROGRESS) {
      pollfd ready{fd, POLLOUT, 0};
      int error = 0;
      socklen_t size = sizeof(error);
      open = poll(&ready, 1, int(connectTimeoutMs_)) == 1 && getsockopt(fd, SOL_SOCKET, SO_ERROR, &error, &size) == 0 &&
             !error;
    }
  }
  freeaddrinfo(found);
  if (!open) {
    if (fd >= 0) ::close(fd);
    return 0;
  }
  fd_ = fd;
  return 1;
}

size_t SimTcpClient::write(const uint8_t* data, const size_t size) {
  size_t sent = 0;
  while (fd_ >= 0 && sent < size) {
    const ssize_t count = ::send(fd_, data + sent, size - sent, MSG_NOSIGNAL);
    if (count > 0) {
      sent += size_t(count);
      continue;
    }
    pollfd ready{fd_, POLLOUT, 0};
    if (errno != EAGAIN || poll(&ready, 1, int(getTimeout())) != 1) break;
  }
  return sent;
}

int SimTcpClient::available() {
  int waiting = 0;
  return fd_ >= 0 && ioctl(fd_, FIONREAD, &waiting) == 0 ? waiting : 0;
}

int SimTcpClient::read() {
  uint8_t byte;
  return read(&byte, 1) == 1 ? byte : -1;
}

int SimTcpClient::read(uint8_t* data, const size_t size) {
  return fd_ >= 0 ? int(::recv(fd_, data, size, MSG_DONTWAIT)) : -1;
}

int SimTcpClient::peek() {
  uint8_t byte;
  return fd_ >= 0 && ::recv(fd_, &byte, 1, MSG_DONTWAIT | MSG_PEEK) == 1 ? byte : -1;
}

void SimTcpClient::stop() {
  if (fd_ >= 0) ::close(fd_);
  fd_ = -1;
}

uint8_t SimTcpClient::connected() {
  if (fd_ < 0) return 0;
  uint8_t byte;
  const ssize_t count = ::recv(fd_, &byte, 1, MSG_DONTWAIT | MSG_PEEK);
  return count > 0 || (count < 0 && errno == EAGAIN);
}

namespace freeink {

// No TLS on the host. An https request is handed to the gateway named by CROSSPOINT_SIM_GATEWAY
// (host:port) with a CONNECT, which stands in for the handshake, and then travels as plain HTTP.
// Like the device's client, a failed first handshake is tried once more.
SecureClient::~SecureClient() { stop(); }
void SecureClient::setCACert(const char* rootCA) { _rootCA = rootCA; }
void SecureClient::setInsecure() { _insecure = true; }
bool SecureClient::tls13Available() { return true; }

bool SecureClient::abortRequested() {
  if (_shouldAbort && _shouldAbort()) _aborted = true;
  return _aborted;
}

int SecureClient::connect(IPAddress ip, const uint16_t port) { return connect(ip.toString().c_str(), port); }

int SecureClient::connect(const char* host, const uint16_t port) {
  _aborted = false;
  return connectWithMethod(host, port, nullptr, "auto") ||
         (!_aborted && connectWithMethod(host, port, nullptr, "tls1.2"));
}

int SecureClient::connectWithMethod(const char* host, const uint16_t port, void*, const char* label) {
  stop();
  const char* gateway = std::getenv("CROSSPOINT_SIM_GATEWAY");
  const std::string address = gateway ? gateway : "";
  const size_t colon = address.rfind(':');
  if (colon == std::string::npos) {
    std::fprintf(stderr, "[SIM] https://%s needs CROSSPOINT_SIM_GATEWAY (see scripts_local/sim_gateway.py)\n", host);
    return 0;
  }
  if (abortRequested()) return 0;
  _transport.setConnectionTimeout(getTimeout());
  if (!_transport.connect(address.substr(0, colon).c_str(), uint16_t(std::atoi(address.c_str() + colon + 1)))) return 0;
  const std::string target = std::string(host) + ":" + std::to_string(port);
  const std::string hello = "CONNECT " + target + " HTTP/1.1\r\nHost: " + target + "\r\n\r\n";
  _transport.write(reinterpret_cast<const uint8_t*>(hello.data()), hello.size());
  const unsigned long started = millis();
  std::string reply;
  while (reply.find("\r\n\r\n") == std::string::npos) {
    const int byte = _transport.read();
    if (byte >= 0) {
      reply += char(byte);
      continue;
    }
    if (abortRequested() || !_transport.connected() || millis() - started >= getTimeout()) {
      std::fprintf(stderr, "[SIM] handshake with %s failed (%s) after %lu ms\n", host, label, millis() - started);
      _transport.stop();
      return 0;
    }
    delay(5);
  }
  _connected = reply.compare(0, 12, "HTTP/1.1 200") == 0;
  if (!_connected) _transport.stop();
  return _connected;
}

size_t SecureClient::write(const uint8_t byte) { return write(&byte, 1); }
size_t SecureClient::write(const uint8_t* data, const size_t size) {
  return _connected ? _transport.write(data, size) : 0;
}
int SecureClient::available() { return _connected ? _transport.available() : 0; }
int SecureClient::read() { return _connected ? _transport.read() : -1; }
int SecureClient::read(uint8_t* data, const size_t size) { return _connected ? _transport.read(data, size) : -1; }
int SecureClient::peek() { return _connected ? _transport.peek() : -1; }
void SecureClient::flush() {}
void SecureClient::stop() {
  _transport.stop();
  _connected = false;
}
uint8_t SecureClient::connected() { return _connected && _transport.connected(); }

}  // namespace freeink
