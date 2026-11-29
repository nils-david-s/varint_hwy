#include "hwy/highway.h"
#include <stdint.h>
extern "C" {
    void call_gcc_vwmacc(const uint8_t* HWY_RESTRICT input, uint16_t* HWY_RESTRICT output);
}
