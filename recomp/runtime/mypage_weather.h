// The weather panel of My Page, shared by the game (mypage.inc) and the launcher. NOT live: a usual temperature for the city, month and hour, and a sky picked from the date.
#pragma once
#include <stdint.h>
static const struct { const char* name; signed char jan, jul, zone; } MP_CITY[21] = {   // mean of January and of July in degrees C, hours from UTC
    {"Imola", 3, 25, 1}, {"Tokyo", 5, 26, 9}, {"London", 5, 19, 0}, {"New York", 1, 25, -5}, {"Los Angeles", 14, 22, -8}, {"Suzuka", 5, 27, 9}, {"Daytona Beach", 15, 28, -5},
    {"Gotemba", 2, 23, 9}, {"Grindelwald", -2, 16, 1}, {"Le Mans", 5, 20, 1}, {"Monza", 3, 25, 1}, {"Nurburg", 0, 17, 1}, {"Monterey", 11, 16, -8}, {"Indianapolis", -2, 24, -5},
    {"Spa", 1, 17, 1}, {"Barcelona", 10, 25, 1}, {"Paris", 5, 20, 1}, {"Stuttgart", 1, 20, 1}, {"Sydney", 23, 13, 10}, {"Hiroshima", 5, 27, 9}, {"Monaco", 10, 25, 1}};
// pictures of the weather movie: 1 sun, 2 heat, 4 sun and a cloud, 5 mostly cloudy, 6 drizzle, 7 rain, 8 heavy rain, 9 thunderstorm, 10 lightning, 11 sleet, 12 snow, 14 hail, 15 wind; at night 18 clear, 19 a cloud, 20 mostly cloudy, 21 rain
static int mp_sky(uint32_t h, int temp, int hour) {
    uint32_t r = (h >> 8) % 100; bool night = hour < 6 || hour >= 19;
    if (r >= 72) return temp <= 0 ? 12 : temp <= 2 ? 11 : r >= 96 && temp > 18 ? 9 : r >= 92 ? 8 : night ? 21 : r >= 82 ? 7 : 6;
    if (r < 30) return night ? 18 : temp >= 33 ? 2 : 1; return r < 52 ? (night ? 19 : 4) : night ? 20 : 5;
}
struct MpWeather { const char* name; int temp, sky; };
static MpWeather mp_forecast(int id, uint32_t year, uint32_t month, uint32_t day, int hour_utc) {   // id 1..21
    const auto& y = MP_CITY[id - 1]; int hour = (hour_utc + y.zone + 24) % 24;
    static const signed char YR[12] = {0, 6, 25, 50, 75, 93, 100, 97, 80, 53, 25, 6}, DAY[24] = {-2, -3, -3, -4, -4, -4, -3, -2, 0, 1, 2, 3, 4, 4, 4, 4, 3, 2, 1, 0, 0, -1, -1, -2};
    uint32_t h = (year * 372u + month * 31u + day) * 2654435761u + id * 40503u; h ^= h >> 15; h *= 2246822519u; h ^= h >> 13;
    int temp = y.jan + (y.jul - y.jan) * YR[(month + 11) % 12] / 100 + DAY[hour] + (int)(h % 5) - 2, sky = mp_sky(h, temp, hour);
    return {y.name, temp, sky};
}
