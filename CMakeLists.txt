cmake_minimum_required(VERSION 3.10)
project(TradeSim)

set(CMAKE_CXX_STANDARD 17)

find_package(Boost REQUIRED)

include_directories(${Boost_INCLUDE_DIRS})

include_directories(Utils)
include_directories(Order)
include_directories(OrderBook)
include_directories(Exchange)
include_directories(Stock)
include_directories(MatchOrder)

add_executable(TradeSim main.cpp 
                           Utils/Utils.cpp 
                           OrderBook/OrderBook.cpp 
                           Exchange/Exchange.cpp 
                           Stock/Stock.cpp 
                           MatchOrder/MatchOrder.cpp)

target_link_libraries(TradeSim ${Boost_LIBRARIES})

# Benchmarks (off by default): cmake -DTRADESIM_BUILD_BENCH=ON .. && make tradesim_bench
option(TRADESIM_BUILD_BENCH "Build benchmarks and the ThreadSanitizer stress driver" OFF)
if(TRADESIM_BUILD_BENCH)
    set(TRADESIM_LIB_SOURCES Utils/Utils.cpp OrderBook/OrderBook.cpp MatchOrder/MatchOrder.cpp)

    add_executable(tradesim_bench bench/bench.cpp ${TRADESIM_LIB_SOURCES})
    # Always optimized, independent of CMAKE_BUILD_TYPE.
    target_compile_options(tradesim_bench PRIVATE -O3)
    target_compile_definitions(tradesim_bench PRIVATE NDEBUG)
    target_link_libraries(tradesim_bench ${Boost_LIBRARIES})

    add_executable(tradesim_tsan_stress bench/tsan_stress.cpp ${TRADESIM_LIB_SOURCES})
    target_link_libraries(tradesim_tsan_stress ${Boost_LIBRARIES})
endif()
