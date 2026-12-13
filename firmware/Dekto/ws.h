// ws.h — a WebSocket client over esp-tls, because the Arduino ESP32 core does
// not ship one and this project takes no external firmware libraries.
//
// Deliberately not general. It talks to one host over TLS with the same
// certificate bundle the HTTPS client uses, sends masked text frames, answers
// the pings the spec makes mandatory, and closes cleanly. No extensions, no
// permessage-deflate, no autobahn ambitions. The framing itself lives in
// ws_frame.h so it can be tested on the host without a radio.
#pragma once
#include "ws_frame.h"
#include "esp_tls.h"
#include <stddef.h>
#include <stdint.h>

namespace Ws {

class Client {
 public:
  ~Client() { close(); }

  // Performs the TLS handshake and the HTTP Upgrade, verifying the server's
  // Sec-WebSocket-Accept against our key. `headers` is a NUL-terminated block
  // of "Name: value\r\n" lines, which is how the Authorization header gets in
  // without this class ever copying the key.
  bool connect(const char* host,uint16_t port,const char* path,const char* headers,uint32_t timeoutMs);

  bool send(uint8_t op,const char* data,size_t len);
  bool sendText(const char* data,size_t len) { return send(OP_TEXT,data,len); }

  // Reads whatever has arrived and feeds it to `parser`. Waits up to `waitMs`
  // for the first byte; 0 makes it a pure poll, which is what lets the caller
  // keep pushing audio without a reader task. False means the connection is
  // finished — check closed() to tell a clean close from a failure.
  bool pump(Parser& parser,uint32_t waitMs);

  void close();
  bool up() const { return tls!=nullptr; }
  bool closed() const { return sawClose; }

  // Answers a ping with the payload the peer sent, per 5.5.3.
  bool pong(const char* data,size_t len) { return send(OP_PONG,data,len); }

 private:
  bool writeAll(const uint8_t* data,size_t len);
  bool readable(uint32_t waitMs);
  esp_tls_t* tls=nullptr;
  // A server may put its first frames in the same TCP segment as the 101, so
  // whatever follows the header terminator is held here and handed to the
  // parser on the first pump rather than being read past and lost.
  uint8_t spill[1024]={};
  size_t spillLen=0;
  bool sawClose=false;
};
}
