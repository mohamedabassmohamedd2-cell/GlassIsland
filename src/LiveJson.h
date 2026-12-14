#pragma once

#include <map>
#include <string>
#include <vector>

namespace LiveJson {
// Structured JSON reader for Live Activities, Weather (Open-Meteo), and Lyrics (LRCLIB).
struct Object {
    std::map<std::string, std::string> strings;
    std::map<std::string, double> numbers;
    std::map<std::string, bool> booleans;
    std::map<std::string, Object> objects;
    std::map<std::string, std::vector<std::string>> stringArrays;
    std::map<std::string, std::vector<double>> numberArrays;
};

bool ParseObject(const std::string& input, Object& output);
bool ParseArray(const std::string& input, std::vector<Object>& output);
}
