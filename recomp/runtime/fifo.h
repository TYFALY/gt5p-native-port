#pragma once
#include <stdint.h>
struct FifoPut { uint32_t off, size, jump, spu; uint64_t tsc; };
extern FifoPut g_fput[256]; extern volatile uint32_t g_nfput;
struct FifoHist { uint32_t off, size, first, spu, n; uint64_t tsc; }; extern FifoHist g_fhist[65536][8];
