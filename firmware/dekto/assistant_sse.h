// Bounded SSE framing, independent of HTTP chunk boundaries and Arduino.
#pragma once
#include <stddef.h>
#include <string.h>
namespace AssistantSse {
class Decoder {
 public:
  using Callback=bool (*)(const char*,void*);
  Decoder(char* storage,size_t capacity,Callback fn,void* context)
      :buf(storage),cap(capacity),callback(fn),ctx(context) {}
  bool feed(const char* data,size_t length) {
    for (size_t i=0;i<length;++i) {
      char c=data[i];
      if (skipLF && c=='\n') { skipLF=false; continue; }
      skipLF=false;
      if (c=='\r' || c=='\n') {
        skipLF=c=='\r';
        if (!lineSize) {
          if (!dispatch()) return false;
          used=0;
        } else {
          if (used+1>=cap) return false;
          buf[used++]='\n'; lineSize=0;
        }
      } else {
        if (!c || used+1>=cap) return false;
        buf[used++]=c; ++lineSize;
      }
    }
    return true;
  }
 private:
  bool dispatch() {
    // Strip event/id/comment fields, joining multiple data lines per SSE spec.
    size_t p=0,out=0;
    bool haveData=false;
    while (p<used) {
      size_t end=p;
      while (end<used && buf[end]!='\n') ++end;
      size_t next=end+1;
      if ((end-p>=5 && !memcmp(buf+p,"data:",5)) ||
          (end-p==4 && !memcmp(buf+p,"data",4))) {
        size_t start=p+(end-p==4?4:5);
        if (start<end && buf[start]==' ') ++start;
        size_t n=end-start;
        if (haveData) buf[out++]='\n';
        memmove(buf+out,buf+start,n); out+=n; haveData=true;
      }
      p=next;
    }
    buf[out]=0;
    return !haveData || callback(buf,ctx);
  }
  char* buf;
  size_t cap,used=0,lineSize=0;
  Callback callback;
  void* ctx;
  bool skipLF=false;
};
// Append-only publication: producer writes beyond the previously published
// prefix. The consumer copies only that prefix and supplies its own terminator.
inline bool append(char* text,size_t cap,size_t& used,const char* delta,bool separate) {
  size_t n=strlen(delta);
  size_t gap=separate && used && n?1:0;
  if (n+gap>=cap-used) return false;
  if (gap) text[used++]='\n';
  memcpy(text+used,delta,n); used+=n; text[used]=0;
  return true;
}
}
