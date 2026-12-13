#pragma once
#include <stdint.h>
#include <stddef.h>
namespace MicSamples {
// Convert the I2S words to centered sample counts in place. Centering can
// exceed int16 range, so retain int32 counts through gain/plot calculations.
inline void center(int32_t* samples,size_t count) {
  if (!count) return;
  int64_t sum=0;
  for(size_t i=0;i<count;++i)sum+=(samples[i]>>16);
  int32_t mean=(int32_t)(sum/(int64_t)count);
  for(size_t i=0;i<count;++i)samples[i]=(samples[i]>>16)-mean;
}
}
