#include "ws.h"
#include <Arduino.h>
#include "esp_crt_bundle.h"
#include "esp_random.h"
#include "mbedtls/base64.h"
#include "mbedtls/sha1.h"
#include <ctype.h>
#include <string.h>
#include <sys/select.h>
#include <sys/time.h>

namespace Ws {
namespace {
constexpr uint32_t WRITE_TIMEOUT_MS=10000;
// 1.3: the fixed GUID the server concatenates with our key before hashing.
constexpr char GUID[]="258EAFA5-E914-47DA-95CA-C5AB0DC85B11";

// Header names are case-insensitive (RFC 7230 3.2), and servers do vary.
const char* findHeader(const char* text,const char* lowerName) {
  size_t n=strlen(lowerName);
  for (const char* p=text;*p;++p) {
    if (p!=text && p[-1]!='\n') continue;
    size_t i=0;
    while (i<n && p[i] && tolower(static_cast<unsigned char>(p[i]))==lowerName[i]) ++i;
    if (i==n) { p+=n; while (*p==' ') ++p; return p; }
  }
  return nullptr;
}
}

bool Client::connect(const char* host,uint16_t port,const char* path,const char* headers,uint32_t timeoutMs) {
  close();
  tls=esp_tls_init();
  if (!tls) return false;
  esp_tls_cfg_t cfg={};
  cfg.crt_bundle_attach=esp_crt_bundle_attach;   // same trust store as the HTTPS client
  cfg.timeout_ms=static_cast<int>(timeoutMs);
  if (esp_tls_conn_new_sync(host,static_cast<int>(strlen(host)),port,&cfg,tls)!=1) { close(); return false; }

  uint8_t nonce[16];
  esp_fill_random(nonce,sizeof(nonce));
  char key[32]={}; size_t keyLen=0;
  if (mbedtls_base64_encode(reinterpret_cast<unsigned char*>(key),sizeof(key),&keyLen,
                            nonce,sizeof(nonce))!=0) { close(); return false; }

  // The Authorization line arrives in `headers`, so the bearer token lives in
  // this buffer for as long as the write takes and is wiped straight after.
  char req[1024];
  int n=snprintf(req,sizeof(req),
    "GET %s HTTP/1.1\r\nHost: %s\r\nUpgrade: websocket\r\nConnection: Upgrade\r\n"
    "Sec-WebSocket-Key: %s\r\nSec-WebSocket-Version: 13\r\n%s\r\n",
    path,host,key,headers?headers:"");
  bool sent=n>0 && n<static_cast<int>(sizeof(req)) &&
            writeAll(reinterpret_cast<const uint8_t*>(req),static_cast<size_t>(n));
  memset(req,0,sizeof(req));
  if (!sent) { close(); return false; }

  // Read exactly as far as the header terminator; anything past it is frames.
  char resp[1024]={}; size_t used=0;
  const char* end=nullptr;
  uint32_t start=millis();
  while (!end) {
    if (used+1>=sizeof(resp) || millis()-start>timeoutMs) { close(); return false; }
    if (!readable(timeoutMs)) { close(); return false; }
    int r=esp_tls_conn_read(tls,resp+used,sizeof(resp)-1-used);
    if (r==ESP_TLS_ERR_SSL_WANT_READ || r==ESP_TLS_ERR_SSL_WANT_WRITE) continue;
    if (r<=0) { close(); return false; }
    used+=static_cast<size_t>(r); resp[used]=0;
    end=strstr(resp,"\r\n\r\n");
  }

  char expected[32]={}; size_t expLen=0;
  {
    // Sec-WebSocket-Accept = base64(sha1(key + GUID)), checked so a proxy that
    // answers 101 without understanding WebSocket cannot be mistaken for a peer.
    char concat[64];
    int c=snprintf(concat,sizeof(concat),"%s%s",key,GUID);
    uint8_t digest[20];
    if (c<=0 || c>=static_cast<int>(sizeof(concat)) ||
        mbedtls_sha1(reinterpret_cast<const unsigned char*>(concat),static_cast<size_t>(c),digest)!=0 ||
        mbedtls_base64_encode(reinterpret_cast<unsigned char*>(expected),sizeof(expected),&expLen,
                              digest,sizeof(digest))!=0) { close(); return false; }
  }
  const char* status=strstr(resp," 101");
  const char* accept=findHeader(resp,"sec-websocket-accept:");
  if (!status || status>strstr(resp,"\r\n") || !accept ||
      strncmp(accept,expected,expLen)!=0) { close(); return false; }

  const char* rest=end+4;
  size_t extra=used-static_cast<size_t>(rest-resp);
  if (extra>sizeof(spill)) { close(); return false; }
  memcpy(spill,rest,extra); spillLen=extra;
  sawClose=false;
  return true;
}

bool Client::writeAll(const uint8_t* data,size_t len) {
  if (!tls) return false;
  size_t off=0;
  uint32_t start=millis();
  while (off<len) {
    int w=esp_tls_conn_write(tls,data+off,len-off);
    if (w>0) { off+=static_cast<size_t>(w); start=millis(); continue; }
    if (w!=ESP_TLS_ERR_SSL_WANT_READ && w!=ESP_TLS_ERR_SSL_WANT_WRITE) return false;
    if (millis()-start>WRITE_TIMEOUT_MS) return false;
    delay(1);
  }
  return true;
}

bool Client::send(uint8_t op,const char* data,size_t len) {
  if (!tls) return false;
  uint8_t mask[4];
  esp_fill_random(mask,sizeof(mask));
  uint8_t h[MAX_HEADER];
  size_t hn=header(h,sizeof(h),op,len,mask);
  if (!hn || !writeAll(h,hn)) return false;
  // Masked in place in a small staging chunk: the caller's buffer is left
  // untouched, and a megabyte of audio never needs a second copy of itself.
  uint8_t chunk[512];
  size_t off=0;
  while (off<len) {
    size_t take=len-off;
    if (take>sizeof(chunk)) take=sizeof(chunk);
    memcpy(chunk,data+off,take);
    maskBytes(chunk,take,mask,off);
    if (!writeAll(chunk,take)) return false;
    off+=take;
  }
  return true;
}

bool Client::readable(uint32_t waitMs) {
  if (!tls) return false;
  if (esp_tls_get_bytes_avail(tls)>0) return true;   // already decrypted, select would not see it
  int fd=-1;
  if (esp_tls_get_conn_sockfd(tls,&fd)!=ESP_OK || fd<0) return false;
  fd_set r; FD_ZERO(&r); FD_SET(fd,&r);
  timeval tv{static_cast<time_t>(waitMs/1000),static_cast<suseconds_t>((waitMs%1000)*1000)};
  return select(fd+1,&r,nullptr,nullptr,&tv)>0;
}

bool Client::pump(Parser& parser,uint32_t waitMs) {
  if (!tls) return false;
  if (spillLen) {
    size_t n=spillLen; spillLen=0;
    if (!parser.feed(spill,n)) return false;
  }
  if (!readable(waitMs)) return true;                // idle, not broken
  uint8_t buf[1024];
  int n=esp_tls_conn_read(tls,buf,sizeof(buf));
  if (n==ESP_TLS_ERR_SSL_WANT_READ || n==ESP_TLS_ERR_SSL_WANT_WRITE) return true;
  if (n==0) { sawClose=true; return false; }
  if (n<0) return false;
  return parser.feed(buf,static_cast<size_t>(n));
}

void Client::close() {
  if (tls) { esp_tls_conn_destroy(tls); tls=nullptr; }
  spillLen=0;
}
}
