#pragma once
#include "Base.h"
#include <stop_token>

struct WeatherLocation { double latitude,longitude; };
struct WeatherReading { int degrees,code; };
std::optional<WeatherReading> currentWeather(std::optional<WeatherLocation>,std::stop_token stop={});
