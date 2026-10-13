/***************************************************************************
    General C++ Helper Functions

    Copyright Chris White.
    See license.txt for more details.
***************************************************************************/

#pragma once

#ifdef CD32X
// CD32X: no std::string (no libstdc++ in the SH2 toolchain).  Short results, each call
// returns its own small buffer (port/cb_core.cpp).
#include "stdint.hpp"

struct CStr
{
    char s[16];
    const char* c_str() const { return s; }
};

class Utils
{
public:
    static CStr to_string(int i);
    static CStr to_string(char c);
    static CStr to_hex_string(int i);
};
#else
#include <string>
#include "stdint.hpp"

class Utils
{
public:
    static std::string to_string(int i);
    static std::string to_string(char c);
    static std::string to_hex_string(int i);
    static uint32_t from_hex_string(std::string s);

private:
};
#endif