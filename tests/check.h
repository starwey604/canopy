#pragma once
#include <chrono>
#include <stdexcept>
#include <thread>
#include <iostream>
using namespace std::chrono_literals;
#define CHECK(expr)                                                                                          \
    do {                                                                                                     \
        if (!(expr))                                                                                         \
            throw std::runtime_error(std::string(__FILE__) + ":" + std::to_string(__LINE__) + " " #expr);    \
    } while (false)
template <class F> void eventually(F done, std::chrono::milliseconds limit = 2s) {
    auto end = std::chrono::steady_clock::now() + limit;
    while (!done()) {
        if (std::chrono::steady_clock::now() >= end)
            throw std::runtime_error("Condition timed out");
        std::this_thread::sleep_for(2ms);
    }
}
#define TEST_END                                                                                             \
    catch (const std::exception& e) {                                                                        \
        std::cerr << e.what() << '\n';                                                                       \
        return 1;                                                                                            \
    }
