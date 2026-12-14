#pragma once
#include <string>

// Launcher smart answers (v1.0 Phase 5): "15 kg to lbs", "42 c to f", "0xff to dec",
// "255 to hex", "time in Tokyo". value is what Enter copies; detail is the line under it.
bool SmartConvert(const std::wstring& query, std::wstring& value, std::wstring& detail);

// Additional launcher conversions: percentages and CSS px/rem/pt values.
bool SmartExtraConvert(const std::wstring& query, std::wstring& value, std::wstring& detail);
