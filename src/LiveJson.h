#pragma once

#include <map>
#include <string>

namespace LiveJson {
// The activity protocol reads flat fields and skips nested extension values.
struct Object {
    std::map<std::string, std::string> strings;
    std::map<std::string, double> numbers;
    std::map<std::string, bool> booleans;
};

bool ParseObject(const std::string& input, Object& output);
}
