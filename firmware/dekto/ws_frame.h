// RFC 6455 framing, independent of any socket, TLS stack or Arduino.
//
// Only the subset a client needs to talk to one known server: masked client
// frames out, reassembled text frames in, and the control frames the spec
// makes mandatory. No extensions, no compression, no server-side masking of
// our own sends. Kept free of IDF headers so the whole codec runs on the host
// under tests/test_ws.cpp, which is where the bit twiddling gets checked.
#pragma once
#include <stddef.h>
#include <stdint.h>
#include <string.h>
namespace Ws {

enum Op : uint8_t { OP_CONT=0x0, OP_TEXT=0x1, OP_BINARY=0x2, OP_CLOSE=0x8, OP_PING=0x9, OP_PONG=0xA };
constexpr size_t MAX_HEADER=14;   // 2 + 8 length + 4 mask
constexpr size_t MAX_CONTROL=125; // 5.5: control payloads cannot be extended

// Client-to-server frames MUST be masked (5.3), so the mask is not optional
// here. Returns the header length, or 0 if `cap` cannot hold it.
inline size_t header(uint8_t* out,size_t cap,uint8_t op,size_t len,const uint8_t mask[4],bool fin=true) {
  size_t n=0;
  size_t need=2+(len<126?0:len<=0xFFFF?2:8)+4;
  if (cap<need) return 0;
  out[n++]=static_cast<uint8_t>((fin?0x80:0)|op);
  if (len<126) out[n++]=static_cast<uint8_t>(0x80|len);
  else if (len<=0xFFFF) {
    out[n++]=0x80|126;
    out[n++]=static_cast<uint8_t>(len>>8); out[n++]=static_cast<uint8_t>(len);
  } else {
    out[n++]=0x80|127;
    for (int i=7;i>=0;--i) out[n++]=static_cast<uint8_t>(static_cast<uint64_t>(len)>>(i*8));
  }
  memcpy(out+n,mask,4); n+=4;
  return n;
}

// XOR is symmetric, so this both masks and unmasks. `offset` is the byte index
// within the payload, which is what lets a large body be masked in chunks
// without staging the whole thing in RAM.
inline void maskBytes(uint8_t* data,size_t len,const uint8_t mask[4],size_t offset=0) {
  for (size_t i=0;i<len;++i) data[i]^=mask[(offset+i)&3];
}

// Reassembles fragmented data frames into whole messages and hands control
// frames straight through. The caller supplies the message buffer, so the
// ceiling on an inbound message is a decision made at the call site.
class Parser {
 public:
  // op is OP_TEXT/OP_BINARY for a completed message, or OP_CLOSE/OP_PING/OP_PONG for control.
  using Handler=bool (*)(uint8_t op,const char* data,size_t len,void* ctx);
  Parser(char* storage,size_t capacity,Handler fn,void* context)
      :buf(storage),cap(capacity),handler(fn),ctx(context) {}

  bool feed(const uint8_t* data,size_t len) {
    size_t i=0;
    while (i<len) {
      if (!inPayload) {
        hdr[got++]=data[i++];
        if (got==2) {
          uint8_t l=hdr[1]&0x7F;
          masked=(hdr[1]&0x80)!=0;
          need=2+(l==126?2:l==127?8:0)+(masked?4:0);
        }
        if (got<2 || got<need) continue;
        if (!begin()) return false;
        continue;
      }
      size_t take=len-i;
      if (take>remaining) take=remaining;
      if (!consume(data+i,take)) return false;
      i+=take; remaining-=take;
      if (!remaining && !finish()) return false;
    }
    return true;
  }

 private:
  // Header complete: decode it and either dispatch an empty frame or open the
  // payload phase.
  bool begin() {
    fin=(hdr[0]&0x80)!=0;
    uint8_t op=hdr[0]&0x0F;
    uint8_t l=hdr[1]&0x7F;
    size_t p=2;
    if (l==126) { remaining=static_cast<size_t>(hdr[2])<<8|hdr[3]; p=4; }
    else if (l==127) {
      uint64_t v=0;
      for (int k=0;k<8;++k) v=(v<<8)|hdr[2+k];
      // A length we could never buffer is a protocol error, not a resize.
      if (v>cap) return false;
      remaining=static_cast<size_t>(v); p=10;
    } else remaining=l;
    if (masked) memcpy(key,hdr+p,4);
    control=(op&0x8)!=0;
    if (control) {
      // 5.5: control frames are never fragmented and never extended.
      if (!fin || remaining>MAX_CONTROL) return false;
      ctrlOp=op; ctrlUsed=0;
    } else {
      if (op==OP_CONT) { if (!fragment) return false; }
      else { if (fragment) return false; msgOp=op; used=0; }
      fragment=!fin;
      // +1 so the reassembled message can always be terminated.
      if (remaining+used+1>cap) return false;
    }
    got=0; need=2; inPayload=true; offset=0;
    return remaining ? true : finish();
  }

  bool consume(const uint8_t* data,size_t n) {
    uint8_t* dst=control ? reinterpret_cast<uint8_t*>(ctrl)+ctrlUsed
                         : reinterpret_cast<uint8_t*>(buf)+used;
    memcpy(dst,data,n);
    if (masked) maskBytes(dst,n,key,offset);
    offset+=n;
    if (control) ctrlUsed+=n; else used+=n;
    return true;
  }

  bool finish() {
    inPayload=false; got=0; need=2;
    if (control) {
      ctrl[ctrlUsed]=0;
      return handler(ctrlOp,ctrl,ctrlUsed,ctx);
    }
    if (fragment) return true;   // more fragments to come
    buf[used]=0;
    size_t n=used; used=0;
    return handler(msgOp,buf,n,ctx);
  }

  char* buf;
  size_t cap;
  Handler handler;
  void* ctx;
  uint8_t hdr[MAX_HEADER]={},key[4]={};
  char ctrl[MAX_CONTROL+1]={};
  size_t got=0,need=2,remaining=0,used=0,ctrlUsed=0,offset=0;
  uint8_t msgOp=OP_TEXT,ctrlOp=OP_PING;
  bool masked=false,fin=true,control=false,inPayload=false,fragment=false;
};
}
