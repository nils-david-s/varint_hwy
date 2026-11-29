#include "hwy/highway.h"
#include <stdint.h>
HWY_BEFORE_NAMESPACE();
namespace HWY_NAMESPACE {
namespace hn = hwy::HWY_NAMESPACE;

#if HWY_TARGET == HWY_RVV

hn::Vec<hn::ScalableTag<uint16_t, 1>> VwmaccGcc(
        hn::Vec<hn::ScalableTag<uint8_t, 0>> sum,
        hn::Vec<hn::ScalableTag<uint8_t, 0>> a,
        hn::Vec<hn::ScalableTag<uint8_t, 0>> b,
        hn::Mask<hn::ScalableTag<uint8_t, 0>> mask) {

    const hn::ScalableTag<uint16_t, 1> dout;
    const hn::ScalableTag<uint8_t, 0> din;
    auto const sum_w = hn::PromoteTo(dout, sum);
    return hn::MaskedMulAddOr(
                sum_w,
                hn::PromoteMaskTo(dout, din, mask),
                hn::PromoteTo(dout, a), 
                hn::PromoteTo(dout, b),
                sum_w);
}

void gcc_vwmacc(const uint8_t* HWY_RESTRICT input, uint16_t* HWY_RESTRICT output) {
    using DW = hn::ScalableTag<uint16_t, 1>;
    const DW dw;
    using VW = hn::Vec<DW>;
    using DN = hn::ScalableTag<uint8_t, 0>;
    const DN dn;
    using VN = hn::Vec<DN>;

    const VN sum = hn::Load(dn, input);
    const VN a = hn::Set(dn, 1);
    const VN b = hn::Set(dn, 2);
    const VW result = VwmaccGcc(
            sum,
            a,
            b,
            hn::FirstN(dn, hn::Lanes(dn)/2));
    hn::Store(result, dw, output);
}

#endif // HWY_TARGET == HWY_RVV
} // namespace HWY_NAMESPACE
HWY_AFTER_NAMESPACE();

extern "C" {
    void call_gcc_vwmacc(const uint8_t* HWY_RESTRICT input, uint16_t* HWY_RESTRICT output) {
        return HWY_STATIC_DISPATCH(gcc_vwmacc)(input, output);
    }
}



