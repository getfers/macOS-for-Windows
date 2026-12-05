#pragma once
#include "Base.h"

struct WeatherLocation { double latitude,longitude; };
struct WeatherReading { int degrees,code; };
std::optional<WeatherReading> currentWeather(WeatherLocation);
