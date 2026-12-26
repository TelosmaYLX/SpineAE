#pragma once
#include <cmath>
#include <iostream>
#include <stdexcept>
#include <string>

#define CHECK(expr) do { if (!(expr)) throw std::runtime_error( \
    std::string(__FILE__) + "(" + std::to_string(__LINE__) + ") " #expr); } while (0)
#define CHECK_NEAR(a,b,eps) CHECK(std::abs((a)-(b)) <= (eps))

template<class F> void expectError(F&& f, const char* part) {
    try { f(); }
    catch (const std::exception& e) { CHECK(std::string(e.what()).find(part) != std::string::npos); return; }
    throw std::runtime_error("Expected an error");
}
template<class F> int runTest(F&& f) {
    try { f(); return 0; }
    catch (const std::exception& e) { std::cerr << e.what() << '\n'; return 1; }
}
