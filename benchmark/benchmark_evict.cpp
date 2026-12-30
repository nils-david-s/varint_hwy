#include <benchmark/benchmark.h>
#include <cstdint>
#include <vector>
#include <random>
#include <limits.h>
#include <linux/perf_event.h>
#include <sys/ioctl.h>
#include <sys/syscall.h>
#include <unistd.h>

#include <varint_hwy_portable.h>
#include <varint_scalar.h>
#include <varint_encode.h>
#if defined(RISCV)
#include <varint_hwy_riscv.h>
#include <varint_decode_vecshift.h>
#elif defined(SVE2)
#include <varint_arm.h>
#endif


struct Dataset {
    std::vector<uint8_t> input;
    std::vector<uint32_t> output;
};

static std::vector<uint8_t> generate_test_data(size_t num_values, uint32_t seed,
                                               int pct_1byte, int pct_2byte,
                                               int pct_3byte, int pct_4byte,
                                               int pct_5byte) {
    std::mt19937 rng(seed);
    std::uniform_int_distribution<int> pct_dist(0, 99);

    // Ranges for each byte length
    std::uniform_int_distribution<uint32_t> dist_1byte(        0,        127);
    std::uniform_int_distribution<uint32_t> dist_2byte(      128,      16383);
    std::uniform_int_distribution<uint32_t> dist_3byte(    16384,    2097151);
    std::uniform_int_distribution<uint32_t> dist_4byte(  2097152,  268435455);
    std::uniform_int_distribution<uint32_t> dist_5byte(268435456, UINT32_MAX);

    std::vector<uint32_t> values(num_values);

    // Cumulative thresholds
    int thresh_1 = pct_1byte;
    int thresh_2 = thresh_1 + pct_2byte;
    int thresh_3 = thresh_2 + pct_3byte;
    int thresh_4 = thresh_3 + pct_4byte;

    for (size_t i = 0; i < num_values; ++i) {
        int roll = pct_dist(rng);
        if (roll < thresh_1) {
            values[i] = dist_1byte(rng);
        }
        else if (roll < thresh_2) {
            values[i] = dist_2byte(rng);
        }
        else if (roll < thresh_3) {
            values[i] = dist_3byte(rng);
        }
        else if (roll < thresh_4) {
            values[i] = dist_4byte(rng);
        }
        else {
            values[i] = dist_5byte(rng);
        }
    }

    // Encode to varints (max 5 bytes per value)
    std::vector<uint8_t> encoded(num_values * 5);
    size_t encoded_size = vbyte_encode(values.data(), num_values, encoded.data());
    encoded.resize(encoded_size);

    return encoded;
}

static Dataset make_dataset(size_t num_values, uint32_t seed,
                            int pct_1byte = 100, int pct_2byte = 0,
                            int pct_3byte = 0, int pct_4byte = 0,
                            int pct_5byte = 0) {
    Dataset ds;
    ds.input = generate_test_data(num_values, seed, pct_1byte, pct_2byte,
                                  pct_3byte, pct_4byte, pct_5byte);
    ds.output.resize(num_values);
    return ds;
}

struct PerfRead {
    uint64_t value;
    uint64_t time_enabled;
    uint64_t time_running;
};

class PerfCounter {
    public:
        PerfCounter(uint64_t event_type, uint64_t event_config, int group_fd = -1) {
            struct perf_event_attr pe = {};
            pe.type = event_type;
            pe.size = sizeof(pe);
            pe.config = event_config;
            pe.disabled = 1;
            pe.exclude_kernel = 1;
            pe.exclude_hv = 1;
            pe.read_format = PERF_FORMAT_TOTAL_TIME_ENABLED |
                PERF_FORMAT_TOTAL_TIME_RUNNING;

            fd_ = syscall(SYS_perf_event_open, &pe, 0, -1, group_fd, 0);
        }

        ~PerfCounter() {
            if (fd_ >= 0) {
                close(fd_);
            }
        }

        int fd() const {
            return fd_;
        }
        bool valid() const { return fd_ >= 0; }

        double read_scaled() {
            PerfRead result{};
            if (fd_ < 0) {
                return 0.0;
            }
            const ssize_t bytes_read = read(fd_, &result, sizeof(result));
            if (bytes_read != sizeof(result) || result.time_running == 0 || result.time_enabled == 0) {
                return -1.0;
            }
            return static_cast<double>(result.value) * 
                    static_cast<double>(result.time_enabled) / 
                    static_cast<double>(result.time_running);
            
        }

        void debug_read(const char* name) {
            PerfRead result{};
            const ssize_t n = read(fd_, &result, sizeof(result));

            if (n != sizeof(result)) {
                perror(name);
                return;
            }

            printf("%s: value=%lu enabled=%lu running=%lu\n",
                   name, result.value,
                   result.time_enabled, result.time_running);
        }
        void start_group() {
            if (fd_ >=0) {
                ioctl(fd_, PERF_EVENT_IOC_RESET, PERF_IOC_FLAG_GROUP);
                ioctl(fd_, PERF_EVENT_IOC_ENABLE, PERF_IOC_FLAG_GROUP);
            }
        }

        void stop_group() {
            if (fd_ >= 0) {
                ioctl(fd_, PERF_EVENT_IOC_DISABLE, PERF_IOC_FLAG_GROUP);
            }
        }


    private:
        int fd_ = -1;
};

enum class CounterGroup {
    Core,
    Cache,
    Stalls,
};

static std::vector<uint8_t>& eviction_buffer() {
    static std::vector<uint8_t> buffer(4 * 1024 * 1024, 1);
    return buffer;
}

static void evict_cache(std::vector<uint8_t>& buffer) {
    volatile uint8_t* ptr = buffer.data();
    uint8_t checksum = 0;

    // Touch one byte per cache line.
    for (size_t i = 0; i < buffer.size(); i += 64) {
        checksum ^= ptr[i];
    }

    benchmark::DoNotOptimize(checksum);
}

template <auto DecoderFn, int P1, int P2, int P3, int P4, int P5, CounterGroup Group>
static void BM(benchmark::State &state) {
    const size_t num_values = static_cast<size_t>(state.range(0));
    auto ds = make_dataset(num_values, 12345, P1, P2, P3, P4, P5);

    auto e_buffer = eviction_buffer();

    size_t total_ints = 0;

    auto run = [&] {
        for (auto _ : state) {
        state.PauseTiming();
        evict_cache(e_buffer);
        state.ResumeTiming();

            size_t n = DecoderFn(ds.input.data(), ds.input.size(), ds.output.data());
            total_ints += n;

            benchmark::DoNotOptimize(n);
            benchmark::DoNotOptimize(ds.output.data());
            benchmark::ClobberMemory();
        }
    };

    if constexpr (Group == CounterGroup::Core) {
        PerfCounter insn_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS);
        PerfCounter cycle_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_CPU_CYCLES, insn_counter.fd());
        PerfCounter branch_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_INSTRUCTIONS, insn_counter.fd());
        PerfCounter branch_misses(PERF_TYPE_HARDWARE, PERF_COUNT_HW_BRANCH_MISSES, insn_counter.fd());

        insn_counter.start_group();
        run();
        insn_counter.stop_group();

        const auto total_instructions = insn_counter.read_scaled();
        const auto total_cycles = cycle_counter.read_scaled();
        const auto total_branches = branch_counter.read_scaled();
        const auto total_branch_misses = branch_misses.read_scaled();
        if (insn_counter.valid()) {
            state.counters["insn/byte"] = benchmark::Counter(
                total_instructions / double(ds.input.size() * state.iterations()),
                benchmark::Counter::kAvgThreads);
            state.counters["insn/int"] = benchmark::Counter(
                total_instructions / double(total_ints),
                benchmark::Counter::kAvgThreads);
            state.counters["branchmissn/branchn"] = benchmark::Counter(
                total_branch_misses / total_branches,
                benchmark::Counter::kAvgThreads);
        }


        if (cycle_counter.valid() && total_cycles > 0) {
            state.counters["bytes/cycle"] = benchmark::Counter(
                double(ds.input.size() * state.iterations()) / total_cycles,
                benchmark::Counter::kAvgThreads);
        }
    }

    else if constexpr (Group == CounterGroup::Cache) {
        PerfCounter insn_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS);
        PerfCounter cache_misses_l1i(PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1I
                                    | (PERF_COUNT_HW_CACHE_OP_READ << 8)
                                    | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16), 
                                    insn_counter.fd());
        PerfCounter cache_misses_l1d(PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_L1D
                                    | (PERF_COUNT_HW_CACHE_OP_READ << 8)
                                    | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16),
                                    insn_counter.fd());


#if defined(RISCV)
        PerfCounter stalled_backend_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_STALLED_CYCLES_BACKEND,
                                    insn_counter.fd());
#endif
#if !defined(RISCV)
        PerfCounter cache_misses_ll(PERF_TYPE_HW_CACHE, PERF_COUNT_HW_CACHE_LL 
                                  | (PERF_COUNT_HW_CACHE_OP_READ << 8) 
                                  | (PERF_COUNT_HW_CACHE_RESULT_MISS << 16),
                                  insn_counter.fd());
#endif

        insn_counter.start_group();
        run();
        insn_counter.stop_group();


        const auto total_cache_misses_l1i = cache_misses_l1i.read_scaled();
        const auto total_cache_misses_l1d = cache_misses_l1d.read_scaled();
        //const auto total_cache_misses_ll = cache_misses_ll.read_scaled();
        const auto total_instructions = insn_counter.read_scaled();
#if defined(RISCV)
        const auto total_stalled_backend = stalled_backend_counter.read_scaled();
#endif
#if !defined(RISCV)
        const auto total_cache_misses_ll = cache_misses_ll.read_scaled();
#endif


        if (insn_counter.valid()) {
            state.counters["chachemissl1in/insn"] = benchmark::Counter(
                total_cache_misses_l1i / total_instructions,
                benchmark::Counter::kAvgThreads);
            state.counters["chachemissl1dn/insn"] = benchmark::Counter(
                total_cache_misses_l1d / total_instructions,
                benchmark::Counter::kAvgThreads);
#if defined(RISCV)
            state.counters["stallbackendn/insn"] = benchmark::Counter(
                total_stalled_backend / total_instructions,
                benchmark::Counter::kAvgThreads);
#endif
#if !defined(RISCV)
            state.counters["chachemissll/insn"] = benchmark::Counter(
                total_cache_misses_ll / total_instructions,
                benchmark::Counter::kAvgThreads);
#endif
        }
    }
    else if constexpr(Group == CounterGroup::Stalls) {
        PerfCounter insn_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_INSTRUCTIONS);
        PerfCounter stalled_frontend_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_STALLED_CYCLES_FRONTEND, insn_counter.fd());
        PerfCounter stalled_backend_counter(PERF_TYPE_HARDWARE, PERF_COUNT_HW_STALLED_CYCLES_BACKEND, insn_counter.fd());

        insn_counter.start_group();
        run();
        insn_counter.stop_group();

        const auto total_instructions = insn_counter.read_scaled();
        const auto total_stalled_frontend = stalled_frontend_counter.read_scaled();
        const auto total_stalled_backend = stalled_backend_counter.read_scaled();

        if (insn_counter.valid()) {
            state.counters["stallfrontendn/insn"] = benchmark::Counter(
                total_stalled_frontend / total_instructions,
                benchmark::Counter::kAvgThreads);
            state.counters["stallbackendn/insn"] = benchmark::Counter(
                total_stalled_backend / total_instructions,
                benchmark::Counter::kAvgThreads);
        }
    }
    state.SetBytesProcessed(int64_t(state.iterations()) * int64_t(ds.input.size()));
}

#define REGISTER_BM(FN, P1, P2, P3, P4, P5) \
    BENCHMARK_TEMPLATE(BM, FN, P1, P2, P3, P4, P5, CounterGroup::Core) \
        ->RangeMultiplier(2)->Range(1 << 8, 1 << 22); \
    BENCHMARK_TEMPLATE(BM, FN, P1, P2, P3, P4, P5, CounterGroup::Cache) \
        ->RangeMultiplier(2)->Range(1 << 8, 1 << 22); 
    // BENCHMARK_TEMPLATE(BM, FN, P1, P2, P3, P4, P5, CounterGroup::Stalls) 
    //    ->RangeMultiplier(2)->Range(1 << 8, 1 << 22); 

#define REGISTER_BM_ARM(FN, P1, P2, P3, P4, P5) \
    BENCHMARK_TEMPLATE(BM, FN, P1, P2, P3, P4, P5, CounterGroup::Core) \
        ->RangeMultiplier(2)->Range(1 << 8, 1 << 20); \
    BENCHMARK_TEMPLATE(BM, FN, P1, P2, P3, P4, P5, CounterGroup::Cache) \
        ->RangeMultiplier(2)->Range(1 << 8, 1 << 20); 


#if !defined(SVE2)
REGISTER_BM(varint_decode_scalar,                            95,  2, 1, 1, 1)
//REGISTER_BM(varint_decode_scalar_tail,                       95,  2, 1, 1, 1)
//REGISTER_BM(call_varint_decode_hwy_portable,                 95,  2, 1, 1, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,          95,  2, 1, 1, 1)
REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,        95,  2, 1, 1, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    95,  2, 1, 1, 1)
#endif
#if defined(RISCV)
REGISTER_BM(varint_decode_vecshift,                          95,  2, 1, 1, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv,                    95,  2, 1, 1, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,           95,  2, 1, 1, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,             95,  2, 1, 1, 1)
REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,            95,  2, 1, 1, 1)
#elif defined(SVE2)
REGISTER_BM_ARM(varint_decode_scalar,                            95,  2, 1, 1, 1)
//REGISTER__ARMBM(varint_decode_scalar_tail,                       95,  2, 1, 1, 1)
REGISTER_BM_ARM(call_varint_decode_hwy_portable_wmacclib,        95,  2, 1, 1, 1)
//REGISTER_BM_ARM(varint_decode_arm,                               95,  2, 1, 1, 1)
REGISTER_BM_ARM(varint_decode_arm_early_branch,                  95,  2, 1, 1, 1)
#endif

//REGISTER_BM(varint_decode_scalar,                            90,  4, 3, 2, 1)
////REGISTER_BM(varint_decode_scalar_tail,                       90,  4, 3, 2, 1)
//REGISTER_BM(call_varint_decode_hwy_portable,                 90,  4, 3, 2, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,          90,  4, 3, 2, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,        90,  4, 3, 2, 1)
////REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    90,  4, 3, 2, 1)
//#if defined(RISCV)
//REGISTER_BM(varint_decode_vecshift,                          90,  4, 3, 2, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv,                    90,  4, 3, 2, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,           90,  4, 3, 2, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,             90,  4, 3, 2, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,            90,  4, 3, 2, 1)
//#elif defined(SVE2)
//REGISTER_BM(varint_decode_arm,                               90,  4, 3, 2, 1)
//REGISTER_BM(varint_decode_arm_early_branch,                  90,  4, 3, 2, 1)
//#endif

#if !defined(SVE2)
REGISTER_BM(varint_decode_scalar,                            81,  7, 6, 5, 1)
//REGISTER_BM(varint_decode_scalar_tail,                       81,  7, 6, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable,                 81,  7, 6, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,          81,  7, 6, 5, 1)
REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,        81,  7, 6, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    81,  7, 6, 5, 1)
#endif
#if defined(RISCV)
REGISTER_BM(varint_decode_vecshift,                          81,  7, 6, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv,                    81,  7, 6, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,           81,  7, 6, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,             81,  7, 6, 5, 1)
REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,            81,  7, 6, 5, 1)
#elif defined(SVE2)
REGISTER_BM_ARM(varint_decode_scalar,                            81,  7, 6, 5, 1)
//REGISTER__ARMBM(varint_decode_scalar_tail,                       81,  7, 6, 5, 1)
REGISTER_BM_ARM(call_varint_decode_hwy_portable_wmacclib,        81,  7, 6, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    81,  7, 6, 5, 1)
//REGISTER_BM_ARM(varint_decode_arm,                               81,  7, 6, 5, 1)
REGISTER_BM_ARM(varint_decode_arm_early_branch,                  81,  7, 6, 5, 1)
#endif

#if !defined(SVE2)
REGISTER_BM(varint_decode_scalar,                            72, 13, 9, 5, 1)
//REGISTER_BM(varint_decode_scalar_tail,                       72, 13, 9, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable,                 72, 13, 9, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,          72, 13, 9, 5, 1)
REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,        72, 13, 9, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    72, 13, 9, 5, 1)
#endif
#if defined(RISCV)
REGISTER_BM(varint_decode_vecshift,                          72, 13, 9, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv,                    72, 13, 9, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,           72, 13, 9, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,             72, 13, 9, 5, 1)
REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,            72, 13, 9, 5, 1)
#elif defined(SVE2)
REGISTER_BM_ARM(varint_decode_scalar,                            72, 13, 9, 5, 1)
//REGISTER__ARMBM(varint_decode_scalar_tail,                       72, 13, 9, 5, 1)
REGISTER_BM_ARM(call_varint_decode_hwy_portable_wmacclib,        72, 13, 9, 5, 1)
//REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    72, 13, 9, 5, 1)
//REGISTER_BM_ARM(varint_decode_arm,                               72, 13, 9, 5, 1)
REGISTER_BM_ARM(varint_decode_arm_early_branch,                  72, 13, 9, 5, 1)
#endif

//REGISTER_BM(varint_decode_scalar,                           100,  0,  0, 0, 0)
////REGISTER_BM(varint_decode_scalar_tail,                      100,  0,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable,                100,  0,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,         100,  0,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,       100,  0,  0, 0, 0)
////REGISTER_BM(call_varint_decode_hwy_portable_early_branch,   100,  0,  0, 0, 0)
//#if defined(RISCV)
//REGISTER_BM(varint_decode_vecshift,                         100,  0,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv,                   100,  0,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,          100,  0,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,            100,  0,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,           100,  0,  0, 0, 0)
//#elif defined(SVE2)
//REGISTER_BM(varint_decode_arm,                              100,  0,  0, 0, 0)
//REGISTER_BM(varint_decode_arm_early_branch,                 100,  0,  0, 0, 0)
//#endif
//
//REGISTER_BM(varint_decode_scalar,                             0, 100,  0, 0, 0)
////REGISTER_BM(varint_decode_scalar_tail,                        0, 100,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable,                  0, 100,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,           0, 100,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,         0, 100,  0, 0, 0)
////REGISTER_BM(call_varint_decode_hwy_portable_early_branch,     0, 100,  0, 0, 0)
//#if defined(RISCV)
//REGISTER_BM(varint_decode_vecshift,                           0, 100,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv,                     0, 100,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,            0, 100,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,              0, 100,  0, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,             0, 100,  0, 0, 0)
//#elif defined(SVE2)
//REGISTER_BM(varint_decode_arm,                                0, 100,  0, 0, 0)
//REGISTER_BM(varint_decode_arm_early_branch,                   0, 100,  0, 0, 0)
//#endif
//
//REGISTER_BM(varint_decode_scalar,                             0,  0, 100, 0, 0)
////REGISTER_BM(varint_decode_scalar_tail,                        0,  0, 100, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable,                  0,  0, 100, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,           0,  0, 100, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,         0,  0, 100, 0, 0)
////REGISTER_BM(call_varint_decode_hwy_portable_early_branch,     0,  0, 100, 0, 0)
//#if defined(RISCV)
//REGISTER_BM(varint_decode_vecshift,                           0,  0, 100, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv,                     0,  0, 100, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,            0,  0, 100, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,              0,  0, 100, 0, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,             0,  0, 100, 0, 0)
//#elif defined(SVE2)
//REGISTER_BM(varint_decode_arm,                                0,  0, 100, 0, 0)
//REGISTER_BM(varint_decode_arm_early_branch,                   0,  0, 100, 0, 0)
//#endif
//
//REGISTER_BM(varint_decode_scalar,                             0,  0, 0, 100, 0)
////REGISTER_BM(varint_decode_scalar_tail,                        0,  0, 0, 100, 0)
//REGISTER_BM(call_varint_decode_hwy_portable,                  0,  0, 0, 100, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,           0,  0, 0, 100, 0)
//REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,         0,  0, 0, 100, 0)
////REGISTER_BM(call_varint_decode_hwy_portable_early_branch,     0,  0, 0, 100, 0)
//#if defined(RISCV)
//REGISTER_BM(varint_decode_vecshift,                           0,  0, 0, 100, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv,                     0,  0, 0, 100, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,            0,  0, 0, 100, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,              0,  0, 0, 100, 0)
//REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,             0,  0, 0, 100, 0)
//#elif defined(SVE2)
//REGISTER_BM(varint_decode_arm,                                0,  0, 0, 100, 0)
//REGISTER_BM(varint_decode_arm_early_branch,                   0,  0, 0, 100, 0)
//#endif
//
//REGISTER_BM(varint_decode_scalar,                             0,  0, 0, 0, 100)
////REGISTER_BM(varint_decode_scalar_tail,                        0,  0, 0, 0, 100)
//REGISTER_BM(call_varint_decode_hwy_portable,                  0,  0, 0, 0, 100)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,           0,  0, 0, 0, 100)
//REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,         0,  0, 0, 0, 100)
////REGISTER_BM(call_varint_decode_hwy_portable_early_branch,     0,  0, 0, 0, 100)
//#if defined(RISCV)
//REGISTER_BM(varint_decode_vecshift,                           0,  0, 0, 0, 100)
//REGISTER_BM(call_varint_decode_hwy_riscv,                     0,  0, 0, 0, 100)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,            0,  0, 0, 0, 100)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,              0,  0, 0, 0, 100)
//REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,             0,  0, 0, 0, 100)
//#elif defined(SVE2)
//REGISTER_BM(varint_decode_arm,                                0,  0, 0, 0, 100)
//REGISTER_BM(varint_decode_arm_early_branch,                   0,  0, 0, 0, 100)
//#endif

#if !defined(SVE2)
REGISTER_BM(varint_decode_scalar,                            20, 20, 20, 20, 20)
//REGISTER_BM(varint_decode_scalar_tail,                       20, 20, 20, 20, 20)
//REGISTER_BM(call_varint_decode_hwy_portable,                 20, 20, 20, 20, 20)
//REGISTER_BM(call_varint_decode_hwy_portable_nomask,          20, 20, 20, 20, 20)
REGISTER_BM(call_varint_decode_hwy_portable_wmacclib,        20, 20, 20, 20, 20)
//REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    20, 20, 20, 20, 20)
#endif
#if defined(RISCV)
REGISTER_BM(varint_decode_vecshift,                          20, 20, 20, 20, 20)
//REGISTER_BM(call_varint_decode_hwy_riscv,                    20, 20, 20, 20, 20)
//REGISTER_BM(call_varint_decode_hwy_riscv_wmacclib,           20, 20, 20, 20, 20)
//REGISTER_BM(call_varint_decode_hwy_riscv_nomask,             20, 20, 20, 20, 20)
REGISTER_BM(call_varint_decode_hwy_riscv_mul_add,            20, 20, 20, 20, 20)
#elif defined(SVE2)
REGISTER_BM_ARM(varint_decode_scalar,                            20, 20, 20, 20, 20)
//REGISTER__ARMBM(varint_decode_scalar_tail,                       20, 20, 20, 20, 20)
REGISTER_BM_ARM(call_varint_decode_hwy_portable_wmacclib,        20, 20, 20, 20, 20)
//REGISTER_BM(call_varint_decode_hwy_portable_early_branch,    20, 20, 20, 20, 20)
//REGISTER_BM_ARM(varint_decode_arm,                               20, 20, 20, 20, 20)
REGISTER_BM_ARM(varint_decode_arm_early_branch,                  20, 20, 20, 20, 20)
#endif

BENCHMARK_MAIN();

