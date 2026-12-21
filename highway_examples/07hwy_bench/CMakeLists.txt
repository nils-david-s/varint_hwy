add_executable(07benchmark_widenmulaccumulate 
    benchmark.cc
)

target_include_directories(07benchmark_widenmulaccumulate PRIVATE
    lib/include
)

target_link_libraries(07benchmark_widenmulaccumulate PRIVATE
    hwy
)

