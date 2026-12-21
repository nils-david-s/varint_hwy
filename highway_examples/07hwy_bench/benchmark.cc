// Copyright 2019 Google LLC
// SPDX-License-Identifier: Apache-2.0
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>  // abort

#include <cmath>  // std::abs
#include <memory>
#include <numeric>  // std::iota, std::inner_product

#undef HWY_TARGET_INCLUDE
#define HWY_TARGET_INCLUDE "hwy/examples/benchmark.cc"
#include "hwy/foreach_target.h"  // IWYU pragma: keep

// Must come after foreach_target.h to avoid redefinition errors.
#include "hwy/aligned_allocator.h"
#include "hwy/highway.h"
#include "hwy/nanobenchmark.h"

HWY_BEFORE_NAMESPACE();
namespace hwy {
namespace HWY_NAMESPACE {
namespace {

// These templates are not found via ADL.
#if HWY_TARGET != HWY_SCALAR
using hwy::HWY_NAMESPACE::CombineShiftRightLanes;
#endif

class TwoArray {
 public:
  // Must be a multiple of the vector lane count * 8.
  static size_t NumItems() { return 3456; }

  TwoArray()
      : a_(AllocateAligned<float>(NumItems() * 2)), b_(a_.get() + NumItems()) {
    // = 1, but compiler doesn't know
    const float init = static_cast<float>(Unpredictable1());
    std::iota(a_.get(), a_.get() + NumItems(), init);
    std::iota(b_, b_ + NumItems(), init);
  }

 protected:
  AlignedFreeUniquePtr<float[]> a_;
  float* b_;
};

class TwoArrayU16 {
 public:
  // Must be a multiple of the vector lane count * 8.
  static size_t NumItems() { return 3456; }

  TwoArrayU16()
      : a_(AllocateAligned<uint16_t>(NumItems() * 2)), b_(a_.get() + NumItems()) {
    // = 1, but compiler doesn't know
    const uint16_t init = static_cast<uint16_t>(Unpredictable1());
    std::iota(a_.get(), a_.get() + NumItems(), init);
    std::iota(b_, b_ + NumItems(), init);
  }

 protected:
  AlignedFreeUniquePtr<uint16_t[]> a_;
    uint16_t* b_;
};

// Measures durations, verifies results, prints timings.
template <class Benchmark>
void RunBenchmark(const char* caption) {
  printf("%10s: ", caption);
  const size_t kNumInputs = 1;
  const size_t num_items = Benchmark::NumItems() * size_t(Unpredictable1());
  const FuncInput inputs[kNumInputs] = {num_items};
  Result results[kNumInputs];

  Benchmark benchmark;

  Params p;
  p.verbose = false;
  p.max_evals = 7;
  p.target_rel_mad = 0.002;
  const size_t num_results = MeasureClosure(
      [&benchmark](const FuncInput input) { return benchmark(input); }, inputs,
      kNumInputs, results, p);
  if (num_results != kNumInputs) {
    HWY_WARN("MeasureClosure failed.\n");
  }

  benchmark.Verify(num_items);

  for (size_t i = 0; i < num_results; ++i) {
    const double cycles_per_item =
        results[i].ticks / static_cast<double>(results[i].input);
    const double mad = results[i].variability * cycles_per_item;
    printf("%6d: %6.3f (+/- %5.3f)\n", static_cast<int>(results[i].input),
           cycles_per_item, mad);
  }
}

void Intro() {
  const float in[16] = {1, 2, 3, 4, 5, 6};
  float out[16];
  const ScalableTag<float> d;  // largest possible vector
  for (size_t i = 0; i < 16; i += Lanes(d)) {
    const auto vec = LoadU(d, in + i);  // no alignment requirement
    auto result = Mul(vec, vec);
    result = Add(result, result);  // can update if not const
    StoreU(result, d, out + i);
  }
  printf("\nF(x)->2*x^2, F(%.0f) = %.1f\n", in[2], out[2]);
}

class BenchmarkWidenMulAccumulate : public TwoArrayU16 {
 public:
  BenchmarkWidenMulAccumulate() : result_{0}, computed_{false} {}

  FuncOutput operator()(const size_t num_items) {
    const ScalableTag<uint16_t> dn;
    const Repartition<uint32_t, decltype(dn)> dw;

    const size_t N = Lanes(dn);
    const size_t iterations = num_items / (2 * N);

    using VW = decltype(Zero(dw));

    VW sum0 = Zero(dw);
    VW sum1 = Zero(dw);

    const uint16_t* const HWY_RESTRICT pa = a_.get();
    const uint16_t* const HWY_RESTRICT pb = b_;

    // Load inputs once, outside the timed loop.
    const auto a0 = Load(dn, pa + 0 * N);
    const auto b0 = Load(dn, pb + 0 * N);

    for (size_t i = 0; i < iterations; ++i) {
      sum0 = WidenMulAccumulate(dw, a0, b0, sum0, sum1);
    }

    sum0 = Add(sum0, sum1);

    result_ = ReduceSum(dw, sum0);
    computed_ = true;

    return static_cast<FuncOutput>(result_);
  }

  void Verify(size_t num_items) {
      if (!computed_) {
        HWY_ABORT("WidenMulAccumulate: must call Verify after benchmark");
      }

      const size_t N = Lanes(ScalableTag<uint16_t>());
      const size_t iterations = num_items / (2 * N);

      const uint64_t one_iteration =
          std::inner_product(a_.get(), a_.get() + N, b_, uint64_t{0});

      const uint64_t expected = one_iteration * iterations;

      if (expected != result_) {
        HWY_ABORT("WidenMulAccumulate: expected %llu actual %u\n",
                  static_cast<unsigned long long>(expected), result_);
      }
  }

 private:
  uint32_t result_;
  bool computed_;
};

class BenchmarkReorderWidenMulAccumulate : public TwoArrayU16 {
 public:
  BenchmarkReorderWidenMulAccumulate() : result_{0}, computed_{false} {}

  FuncOutput operator()(const size_t num_items) {
    const ScalableTag<uint16_t> dn;
    const Repartition<uint32_t, decltype(dn)> dw;

    const size_t N = Lanes(dn);
    const size_t iterations = num_items / (2 * N);

    using VW = decltype(Zero(dw));

    VW sum0 = Zero(dw);
    VW sum1 = Zero(dw);

    const uint16_t* const HWY_RESTRICT pa = a_.get();
    const uint16_t* const HWY_RESTRICT pb = b_;

    // Load inputs once, outside the timed loop.
    const auto a0 = Load(dn, pa + 0 * N);
    const auto b0 = Load(dn, pb + 0 * N);

    for (size_t i = 0; i < iterations; ++i) {
      sum0 = ReorderWidenMulAccumulate(dw, a0, b0, sum0, sum1);
    }

    sum0 = Add(sum0, sum1);

    result_ = ReduceSum(dw, sum0);
    computed_ = true;

    return static_cast<FuncOutput>(result_);
  }

  void Verify(size_t num_items) {
      if (!computed_) {
        HWY_ABORT("ReorderWidenMulAccumulate: must call Verify after benchmark");
      }

      const size_t N = Lanes(ScalableTag<uint16_t>());
      const size_t iterations = num_items / (2 * N);

      const uint64_t one_iteration =
        std::inner_product(a_.get(), a_.get() + N, b_, uint64_t{0});

      const uint64_t expected = one_iteration * iterations;

      if (expected != result_) {
        HWY_ABORT("ReorderWidenMulAccumulate: expected %llu actual %u\n",
                  static_cast<unsigned long long>(expected), result_);
      }
  }

 private:
  uint32_t result_;
  bool computed_;
};

class BenchmarkWidenMulAccumulateLoad : public TwoArrayU16 {
 public:
  BenchmarkWidenMulAccumulateLoad() : result_{0}, computed_{false} {}

  FuncOutput operator()(const size_t num_items) {
    const ScalableTag<uint16_t> dn;
    const Repartition<uint32_t, decltype(dn)> dw;

    const size_t N = Lanes(dn);
    const size_t iterations = num_items / (2 * N);

    using VW = decltype(Zero(dw));

    VW sum0 = Zero(dw);
    VW sum1 = Zero(dw);

    const uint16_t* const HWY_RESTRICT pa = a_.get();
    const uint16_t* const HWY_RESTRICT pb = b_;

    for (size_t i = 0; i < iterations; ++i) {
      const size_t offset = i * N;

      const auto a0 = Load(dn, pa + offset);
      const auto b0 = Load(dn, pb + offset);

      sum0 = WidenMulAccumulate(dw, a0, b0, sum0, sum1);
    }

    sum0 = Add(sum0, sum1);

    result_ = ReduceSum(dw, sum0);
    computed_ = true;

    return static_cast<FuncOutput>(result_);
  }

  void Verify(size_t num_items) {
    if (!computed_) {
      HWY_ABORT("WidenMulAccumulateLoad: must call Verify after benchmark");
    }

    const size_t N = Lanes(ScalableTag<uint16_t>());
    const size_t iterations = num_items / (2 * N);
    const size_t elements = iterations * N;

    const uint64_t expected =
        std::inner_product(a_.get(), a_.get() + elements, b_,
                           uint64_t{0});

    if (expected != result_) {
      HWY_ABORT("WidenMulAccumulateLoad: expected %llu actual %u\n",
                static_cast<unsigned long long>(expected), result_);
    }
  }

 private:
  uint32_t result_;
  bool computed_;
};
class BenchmarkReorderWidenMulAccumulateLoad : public TwoArrayU16 {
 public:
  BenchmarkReorderWidenMulAccumulateLoad() : result_{0}, computed_{false} {}

  FuncOutput operator()(const size_t num_items) {
    const ScalableTag<uint16_t> dn;
    const Repartition<uint32_t, decltype(dn)> dw;

    const size_t N = Lanes(dn);
    const size_t iterations = num_items / (2 * N);

    using VW = decltype(Zero(dw));

    VW sum0 = Zero(dw);
    VW sum1 = Zero(dw);

    const uint16_t* const HWY_RESTRICT pa = a_.get();
    const uint16_t* const HWY_RESTRICT pb = b_;

    for (size_t i = 0; i < iterations; ++i) {
      const size_t offset = i * N;

      const auto a0 = Load(dn, pa + offset);
      const auto b0 = Load(dn, pb + offset);

      sum0 = ReorderWidenMulAccumulate(dw, a0, b0, sum0, sum1);
    }

    sum0 = Add(sum0, sum1);

    result_ = ReduceSum(dw, sum0);
    computed_ = true;

    return static_cast<FuncOutput>(result_);
  }

  void Verify(size_t num_items) {
    if (!computed_) {
      HWY_ABORT("ReorderWidenMulAccumulateLoad: must call Verify after benchmark");
    }

    const size_t N = Lanes(ScalableTag<uint16_t>());
    const size_t iterations = num_items / (2 * N);
    const size_t elements = iterations * N;

    const uint64_t expected =
        std::inner_product(a_.get(), a_.get() + elements, b_,
                           uint64_t{0});

    if (expected != result_) {
      HWY_ABORT("ReorderWidenMulAccumulateLoad: expected %llu actual %u\n",
                static_cast<unsigned long long>(expected), result_);
    }
  }

 private:
  uint32_t result_;
  bool computed_;
};

void RunBenchmarks() {
  Intro();
  printf("------------------------ %s\n", TargetName(HWY_TARGET));
  RunBenchmark<BenchmarkWidenMulAccumulate>("Widen");
  RunBenchmark<BenchmarkReorderWidenMulAccumulate>("ReorderWiden");
  RunBenchmark<BenchmarkWidenMulAccumulateLoad>("WidenLoad");
  RunBenchmark<BenchmarkReorderWidenMulAccumulateLoad>("ReorderWidenLoad");
}

}  // namespace
// NOLINTNEXTLINE(google-readability-namespace-comments)
}  // namespace HWY_NAMESPACE
}  // namespace hwy
HWY_AFTER_NAMESPACE();

#if HWY_ONCE
namespace hwy {
namespace {
HWY_EXPORT(RunBenchmarks);

void Run() {
  for (int64_t target : SupportedAndGeneratedTargets()) {
    SetSupportedTargetsForTest(target);
    HWY_DYNAMIC_DISPATCH(RunBenchmarks)();
  }
  SetSupportedTargetsForTest(0);  // Reset the mask afterwards.
}

}  // namespace
}  // namespace hwy

int main(int /*argc*/, char** /*argv*/) {
  hwy::Run();
  return 0;
}
#endif  // HWY_ONCE
