#include "Weather.h"
#include <winhttp.h>
#include <nlohmann/json.hpp>
#include <format>

namespace {
struct InternetHandle {
    HINTERNET value;
    ~InternetHandle(){if(value) WinHttpCloseHandle(value);}
};
}
std::optional<WeatherReading> currentWeather(WeatherLocation location) {
    InternetHandle session{WinHttpOpen(L"macOS-for-Windows/1",WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY,
                                      WINHTTP_NO_PROXY_NAME,WINHTTP_NO_PROXY_BYPASS,0)};
    if(!session.value) return {};
    WinHttpSetTimeouts(session.value,1800,1800,1800,1800);
    InternetHandle remote{WinHttpConnect(session.value,L"api.open-meteo.com",INTERNET_DEFAULT_HTTPS_PORT,0)};
    if(!remote.value) return {};
    auto query=std::format(L"/v1/forecast?latitude={:.2f}&longitude={:.2f}&current=temperature_2m,weather_code",
                           location.latitude,location.longitude);
    InternetHandle request{WinHttpOpenRequest(remote.value,L"GET",query.c_str(),nullptr,
                          WINHTTP_NO_REFERER,WINHTTP_DEFAULT_ACCEPT_TYPES,WINHTTP_FLAG_SECURE)};
    if(!request.value || !WinHttpSendRequest(request.value,nullptr,0,nullptr,0,0,0) ||
       !WinHttpReceiveResponse(request.value,nullptr)) return {};
    DWORD status{},length=sizeof(status);
    if(!WinHttpQueryHeaders(request.value,WINHTTP_QUERY_STATUS_CODE|WINHTTP_QUERY_FLAG_NUMBER,
                            WINHTTP_HEADER_NAME_BY_INDEX,&status,&length,WINHTTP_NO_HEADER_INDEX) || status!=200)
        return {};
    std::string body;
    char buffer[2048];
    for(DWORD read{};;) {
        if(!WinHttpReadData(request.value,buffer,sizeof(buffer),&read)) return {};
        if(!read) break;
        if(body.size()+read>16384) return {};
        body.append(buffer,read);
    }
    const auto json=nlohmann::json::parse(body,nullptr,false);
    if(!json.contains("current")) return {};
    const auto& now=json["current"];
    if(!now.contains("temperature_2m") || !now["temperature_2m"].is_number() ||
       !now.contains("weather_code") || !now["weather_code"].is_number_integer()) return {};
    double degrees=now["temperature_2m"].get<double>();
    int code=now["weather_code"].get<int>();
    if(!std::isfinite(degrees) || degrees < -120 || degrees >120 || code<0 || code>99) return {};
    return WeatherReading{int(std::lround(degrees)),code};
}
