add_library(06gcc_vwmacc STATIC
    lib/src/gcc_vwmacc.cpp
)

target_include_directories(06gcc_vwmacc PRIVATE
    lib/include
)

target_link_libraries(06gcc_vwmacc PRIVATE hwy)

set(GCC_DUMP_DIR "${CMAKE_CURRENT_BINARY_DIR}/gcc-dumps/")
file(MAKE_DIRECTORY "${GCC_DUMP_DIR}")
target_compile_options(06gcc_vwmacc PRIVATE
    -fdump-tree-all
    -fdump-rtl-all
    -dumpdir "${GCC_DUMP_DIR}/"
)
