#pragma once

// The firmware's own HTTP client, over host sockets: its timeouts, retries, redirects, chunking
// and cancellation are the code that runs on the reader.
#include <WiFiClient.h>
#define WiFiClient SimTcpClient
#include "../../freeink-sdk/libs/network/SecureNet/include/SecureHttpClient.h"
#undef WiFiClient
