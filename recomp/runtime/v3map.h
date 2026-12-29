// Places of the v01.00 program in v03.00 (NOTES by). Found by lining up matched functions; v3_at(a) = `a` of v01.00 in the program that is running.
#pragma once
extern bool g_v1;
static inline uint32_t v3_at(uint32_t a) {
    if (g_v1) return a;
    switch (a) {
    case 0x003F41E0u: return 0x003A3C50u;   // getServerOption
    case 0x003E5460u: return 0x003B3FF0u;   // getWeather
    case 0x003E25E0u: return 0x003A4368u;   // getBetterTime
    case 0x00A11BF8u: return 0x00C26BC8u;   // std::string from text
    case 0x008678B0u: return 0x009B69A0u;   // string object
    case 0x008245B0u: return 0x00A15EA8u;   // map object
    case 0x00814770u: return 0x00A188D8u;   // integer object
    case 0x00F801E8u: return 0x012837B0u;   // an event's time limit in steps
    case 0x00F80400u: return 0x01283970u;   // part of a step
    case 0x00F84090u: return 0x01287E08u;
    case 0x00F7D140u: return 0x0127FF18u;
    case 0x0102233Cu: return 0x01336B94u;   // SPU job queue
    case 0x0119CAA0u: return 0x016FA6A0u;   // geometry ring records
    case 0x0103E241u: return 0x01353A11u;   // friction circle of the other cars
    case 0x00F63DB8u: return 0x01263260u;   // menu script: evaluate a variable
    case 0x00F641D0u: return 0x01263588u;   // menu script: &&
    case 0x00F641A8u: return 0x01263560u;   // menu script: ||
    }
    return a;
}
