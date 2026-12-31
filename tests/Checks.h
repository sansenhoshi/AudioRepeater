#pragma once
#include <iostream>
#include <stdexcept>
#include <string>
#include <cstdlib>

inline int assertions = 0;
inline void verify(bool ok, const char* cond, const char* file, int line) {
    ++assertions;
    if (!ok) {
        throw std::runtime_error(std::string(file) + ":" + std::to_string(line) + " " + cond);
    }
}
#define CHECK(...) verify(bool(__VA_ARGS__), #__VA_ARGS__, __FILE__, __LINE__)
