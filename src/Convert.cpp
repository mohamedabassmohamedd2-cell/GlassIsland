#include "Convert.h"
#include <windows.h>
#include <algorithm>
#include <cmath>
#include <cwctype>
#include <string>
#include <vector>

namespace {
std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) c = static_cast<wchar_t>(towlower(c));
    return s;
}
std::wstring Trim(std::wstring s) {
    while (!s.empty() && iswspace(s.back())) s.pop_back();
    size_t i = 0;
    while (i < s.size() && iswspace(s[i])) ++i;
    return s.substr(i);
}
std::wstring Num(double v) {
    wchar_t b[64];
    if (std::fabs(v) >= 1e-4 && std::fabs(v) < 1e12) {
        swprintf_s(b, L"%.6f", v);
        std::wstring s = b;  // strip trailing zeros
        while (s.find(L'.') != std::wstring::npos && (s.back() == L'0' || s.back() == L'.')) {
            const bool dot = s.back() == L'.';
            s.pop_back();
            if (dot) break;
        }
        return s;
    }
    swprintf_s(b, L"%.6g", v);
    return b;
}

// ---------------------------------------------------------------- units
enum Cat { Length, Mass, Temp, Volume, Speed, Data, Area, Time };
struct Unit {
    const wchar_t* names;  // '|'-separated aliases
    Cat cat;
    double factor;         // to the category's base unit (Temp: special)
    const wchar_t* show;
};
const Unit kUnits[] = {
    {L"mm|millimeter|millimeters|millimetre|millimetres", Length, 0.001, L"mm"},
    {L"cm|centimeter|centimeters|centimetre|centimetres", Length, 0.01, L"cm"},
    {L"m|meter|meters|metre|metres", Length, 1, L"m"},
    {L"km|kilometer|kilometers|kilometre|kilometres", Length, 1000, L"km"},
    {L"in|inch|inches|\"", Length, 0.0254, L"in"},
    {L"ft|foot|feet|'", Length, 0.3048, L"ft"},
    {L"yd|yard|yards", Length, 0.9144, L"yd"},
    {L"mi|mile|miles", Length, 1609.344, L"mi"},
    {L"nmi|nautical mile|nautical miles", Length, 1852, L"nmi"},
    {L"mg|milligram|milligrams", Mass, 0.001, L"mg"},
    {L"g|gram|grams", Mass, 1, L"g"},
    {L"kg|kilo|kilos|kilogram|kilograms", Mass, 1000, L"kg"},
    {L"t|tonne|tonnes|ton|tons", Mass, 1e6, L"t"},
    {L"oz|ounce|ounces", Mass, 28.349523125, L"oz"},
    {L"lb|lbs|pound|pounds", Mass, 453.59237, L"lb"},
    {L"st|stone|stones", Mass, 6350.29318, L"st"},
    {L"c|°c|celsius|centigrade", Temp, 0, L"°C"},
    {L"f|°f|fahrenheit", Temp, 1, L"°F"},
    {L"k|kelvin", Temp, 2, L"K"},
    {L"ml|milliliter|milliliters|millilitre|millilitres", Volume, 0.001, L"mL"},
    {L"l|liter|liters|litre|litres", Volume, 1, L"L"},
    {L"gal|gallon|gallons", Volume, 3.785411784, L"gal"},
    {L"qt|quart|quarts", Volume, 0.946352946, L"qt"},
    {L"pt|pint|pints", Volume, 0.473176473, L"pt"},
    {L"cup|cups", Volume, 0.2365882365, L"cups"},
    {L"floz|fl oz|fluid ounce|fluid ounces", Volume, 0.0295735295625, L"fl oz"},
    {L"tbsp|tablespoon|tablespoons", Volume, 0.01478676478125, L"tbsp"},
    {L"tsp|teaspoon|teaspoons", Volume, 0.00492892159375, L"tsp"},
    {L"kmh|km/h|kph|kmph", Speed, 1 / 3.6, L"km/h"},
    {L"mph", Speed, 0.44704, L"mph"},
    {L"m/s|mps", Speed, 1, L"m/s"},
    {L"kn|knot|knots", Speed, 0.514444, L"kn"},
    {L"b|byte|bytes", Data, 1, L"B"},
    {L"kb|kilobyte|kilobytes", Data, 1e3, L"KB"},
    {L"mb|megabyte|megabytes", Data, 1e6, L"MB"},
    {L"gb|gigabyte|gigabytes", Data, 1e9, L"GB"},
    {L"tb|terabyte|terabytes", Data, 1e12, L"TB"},
    {L"kib", Data, 1024.0, L"KiB"},
    {L"mib", Data, 1048576.0, L"MiB"},
    {L"gib", Data, 1073741824.0, L"GiB"},
    {L"tib", Data, 1099511627776.0, L"TiB"},
    {L"m2|sqm|square meter|square meters|square metre|square metres", Area, 1, L"m²"},
    {L"km2|square kilometer|square kilometers", Area, 1e6, L"km²"},
    {L"ft2|sqft|square foot|square feet", Area, 0.09290304, L"ft²"},
    {L"acre|acres", Area, 4046.8564224, L"acres"},
    {L"ha|hectare|hectares", Area, 1e4, L"ha"},
    {L"s|sec|secs|second|seconds", Time, 1, L"s"},
    {L"min|mins|minute|minutes", Time, 60, L"min"},
    {L"h|hr|hrs|hour|hours", Time, 3600, L"h"},
    {L"d|day|days", Time, 86400, L"days"},
    {L"wk|week|weeks", Time, 604800, L"weeks"},
};

const Unit* FindUnit(const std::wstring& name) {
    for (const Unit& u : kUnits) {
        std::wstring all = u.names;
        size_t p = 0;
        while (p <= all.size()) {
            const size_t e = all.find(L'|', p);
            if (all.substr(p, e == std::wstring::npos ? std::wstring::npos : e - p) == name) return &u;
            if (e == std::wstring::npos) break;
            p = e + 1;
        }
    }
    return nullptr;
}

double ToKelvin(double v, double kind) { return kind == 0 ? v + 273.15 : kind == 1 ? (v - 32) * 5 / 9 + 273.15 : v; }
double FromKelvin(double k, double kind) { return kind == 0 ? k - 273.15 : kind == 1 ? (k - 273.15) * 9 / 5 + 32 : k; }

// "<lhs> to|in|as <rhs>"
bool Split(const std::wstring& q, std::wstring& lhs, std::wstring& rhs) {
    for (const wchar_t* sep : {L" to ", L" in ", L" as ", L" into "}) {
        const size_t p = q.rfind(sep);
        if (p != std::wstring::npos && p > 0) {
            lhs = Trim(q.substr(0, p));
            rhs = Trim(q.substr(p + wcslen(sep)));
            return !lhs.empty() && !rhs.empty();
        }
    }
    return false;
}

bool Units(const std::wstring& q, std::wstring& value, std::wstring& detail) {
    std::wstring lhs, rhs;
    if (!Split(q, lhs, rhs)) return false;
    wchar_t* end = nullptr;
    std::wstring num = lhs;
    num.erase(std::remove(num.begin(), num.end(), L','), num.end());
    const double v = wcstod(num.c_str(), &end);
    if (end == num.c_str()) return false;
    const std::wstring from = Trim(end);
    const Unit* a = FindUnit(from);
    const Unit* b = FindUnit(rhs);
    if (!a || !b || a->cat != b->cat) return false;
    const double r = a->cat == Temp ? FromKelvin(ToKelvin(v, a->factor), b->factor) : v * a->factor / b->factor;
    if (!std::isfinite(r)) return false;
    value = Num(r);
    detail = Num(v) + L" " + a->show + L" = " + value + L" " + b->show + L"   ·   Enter copies the number";
    return true;
}

// ---------------------------------------------------------------- number bases
bool Bases(const std::wstring& q, std::wstring& value, std::wstring& detail) {
    std::wstring lhs, rhs;
    if (!Split(q, lhs, rhs)) return false;
    int to = rhs == L"dec" || rhs == L"decimal" ? 10 : rhs == L"hex" || rhs == L"hexadecimal" ? 16
           : rhs == L"bin" || rhs == L"binary" ? 2 : rhs == L"oct" || rhs == L"octal" ? 8 : 0;
    if (!to) return false;
    std::wstring s = lhs;
    s.erase(std::remove(s.begin(), s.end(), L'_'), s.end());
    int from = 10;
    if (s.size() > 2 && s[0] == L'0' && (s[1] == L'x' || s[1] == L'b' || s[1] == L'o')) {
        from = s[1] == L'x' ? 16 : s[1] == L'b' ? 2 : 8;
        s = s.substr(2);
    } else if (!s.empty() && s[0] == L'#') {
        from = 16;
        s = s.substr(1);
    }
    if (s.empty()) return false;
    wchar_t* end = nullptr;
    const unsigned long long n = wcstoull(s.c_str(), &end, from);
    if (*end) return false;
    wchar_t buf[80]{};
    if (to == 10) swprintf_s(buf, L"%llu", n);
    else if (to == 16) swprintf_s(buf, L"0x%llX", n);
    else if (to == 8) swprintf_s(buf, L"0o%llo", n);
    else {
        std::wstring bits;
        unsigned long long m = n;
        do {
            bits.insert(bits.begin(), static_cast<wchar_t>(L'0' + (m & 1)));
            m >>= 1;
        } while (m);
        swprintf_s(buf, L"0b%s", bits.c_str());
    }
    value = buf;
    detail = lhs + L" in base " + std::to_wstring(to) + L"   ·   Enter copies it";
    return true;
}

// ---------------------------------------------------------------- world time
struct City {
    const wchar_t* name;
    const wchar_t* zone;  // Windows time zone key
};
const City kCities[] = {
    {L"tokyo", L"Tokyo Standard Time"}, {L"osaka", L"Tokyo Standard Time"}, {L"seoul", L"Korea Standard Time"},
    {L"beijing", L"China Standard Time"}, {L"shanghai", L"China Standard Time"}, {L"hong kong", L"China Standard Time"},
    {L"taipei", L"Taipei Standard Time"}, {L"singapore", L"Singapore Standard Time"}, {L"kuala lumpur", L"Singapore Standard Time"},
    {L"bangkok", L"SE Asia Standard Time"}, {L"jakarta", L"SE Asia Standard Time"}, {L"manila", L"Singapore Standard Time"},
    {L"delhi", L"India Standard Time"}, {L"new delhi", L"India Standard Time"}, {L"mumbai", L"India Standard Time"},
    {L"bangalore", L"India Standard Time"}, {L"karachi", L"Pakistan Standard Time"}, {L"dhaka", L"Bangladesh Standard Time"},
    {L"dubai", L"Arabian Standard Time"}, {L"abu dhabi", L"Arabian Standard Time"}, {L"riyadh", L"Arab Standard Time"},
    {L"mecca", L"Arab Standard Time"}, {L"makkah", L"Arab Standard Time"}, {L"jeddah", L"Arab Standard Time"},
    {L"doha", L"Arab Standard Time"}, {L"kuwait", L"Arab Standard Time"}, {L"tehran", L"Iran Standard Time"},
    {L"istanbul", L"Turkey Standard Time"}, {L"moscow", L"Russian Standard Time"}, {L"cairo", L"Egypt Standard Time"},
    {L"alexandria", L"Egypt Standard Time"}, {L"giza", L"Egypt Standard Time"}, {L"jerusalem", L"Israel Standard Time"},
    {L"amman", L"Jordan Standard Time"}, {L"beirut", L"Middle East Standard Time"}, {L"baghdad", L"Arabic Standard Time"},
    {L"nairobi", L"E. Africa Standard Time"}, {L"johannesburg", L"South Africa Standard Time"}, {L"lagos", L"W. Central Africa Standard Time"},
    {L"casablanca", L"Morocco Standard Time"}, {L"tunis", L"W. Central Africa Standard Time"}, {L"algiers", L"W. Central Africa Standard Time"},
    {L"athens", L"GTB Standard Time"}, {L"kyiv", L"FLE Standard Time"}, {L"kiev", L"FLE Standard Time"}, {L"helsinki", L"FLE Standard Time"},
    {L"berlin", L"W. Europe Standard Time"}, {L"paris", L"Romance Standard Time"}, {L"madrid", L"Romance Standard Time"},
    {L"rome", L"W. Europe Standard Time"}, {L"amsterdam", L"W. Europe Standard Time"}, {L"vienna", L"W. Europe Standard Time"},
    {L"zurich", L"W. Europe Standard Time"}, {L"stockholm", L"W. Europe Standard Time"}, {L"warsaw", L"Central European Standard Time"},
    {L"prague", L"Central Europe Standard Time"}, {L"london", L"GMT Standard Time"}, {L"dublin", L"GMT Standard Time"},
    {L"lisbon", L"GMT Standard Time"}, {L"reykjavik", L"Greenwich Standard Time"}, {L"utc", L"UTC"}, {L"gmt", L"UTC"},
    {L"new york", L"Eastern Standard Time"}, {L"nyc", L"Eastern Standard Time"}, {L"toronto", L"Eastern Standard Time"},
    {L"washington", L"Eastern Standard Time"}, {L"boston", L"Eastern Standard Time"}, {L"miami", L"Eastern Standard Time"},
    {L"chicago", L"Central Standard Time"}, {L"houston", L"Central Standard Time"}, {L"dallas", L"Central Standard Time"},
    {L"mexico city", L"Central Standard Time (Mexico)"}, {L"denver", L"Mountain Standard Time"}, {L"phoenix", L"US Mountain Standard Time"},
    {L"los angeles", L"Pacific Standard Time"}, {L"la", L"Pacific Standard Time"}, {L"san francisco", L"Pacific Standard Time"},
    {L"seattle", L"Pacific Standard Time"}, {L"vancouver", L"Pacific Standard Time"}, {L"anchorage", L"Alaskan Standard Time"},
    {L"honolulu", L"Hawaiian Standard Time"}, {L"sao paulo", L"E. South America Standard Time"}, {L"rio", L"E. South America Standard Time"},
    {L"buenos aires", L"Argentina Standard Time"}, {L"bogota", L"SA Pacific Standard Time"}, {L"lima", L"SA Pacific Standard Time"},
    {L"santiago", L"Pacific SA Standard Time"}, {L"sydney", L"AUS Eastern Standard Time"}, {L"melbourne", L"AUS Eastern Standard Time"},
    {L"brisbane", L"E. Australia Standard Time"}, {L"perth", L"W. Australia Standard Time"}, {L"adelaide", L"Cen. Australia Standard Time"},
    {L"auckland", L"New Zealand Standard Time"},
};

bool WorldTime(const std::wstring& q, std::wstring& value, std::wstring& detail) {
    std::wstring city;
    for (const wchar_t* pre : {L"time in ", L"what time is it in ", L"time at "})
        if (q.rfind(pre, 0) == 0) city = Trim(q.substr(wcslen(pre)));
    if (city.empty()) return false;
    const City* hit = nullptr;
    for (const City& c : kCities)
        if (city == c.name) hit = &c;
    if (!hit) return false;
    DYNAMIC_TIME_ZONE_INFORMATION tz{};
    bool found = false;
    for (DWORD i = 0; EnumDynamicTimeZoneInformation(i, &tz) == ERROR_SUCCESS; ++i)
        if (!wcscmp(tz.TimeZoneKeyName, hit->zone)) {
            found = true;
            break;
        }
    if (!found) return false;
    SYSTEMTIME utc, there;
    GetSystemTime(&utc);
    if (!SystemTimeToTzSpecificLocalTimeEx(&tz, &utc, &there)) return false;
    wchar_t t[32]{}, d[64]{};
    GetTimeFormatEx(LOCALE_NAME_USER_DEFAULT, TIME_NOSECONDS, &there, nullptr, t, 32);
    GetDateFormatEx(LOCALE_NAME_USER_DEFAULT, 0, &there, L"dddd d MMM", d, 64, nullptr);
    // offset from here
    SYSTEMTIME local;
    GetLocalTime(&local);
    FILETIME a, b;
    SystemTimeToFileTime(&there, &a);
    SystemTimeToFileTime(&local, &b);
    const long long diffMin = (static_cast<long long>((ULARGE_INTEGER{a.dwLowDateTime, a.dwHighDateTime}).QuadPart) -
                               static_cast<long long>((ULARGE_INTEGER{b.dwLowDateTime, b.dwHighDateTime}).QuadPart)) /
                              600000000LL;
    const long long rounded = (diffMin >= 0 ? diffMin + 7 : diffMin - 7) / 15 * 15;
    wchar_t off[48];
    if (rounded == 0) wcscpy_s(off, L"same time as here");
    else if (rounded % 60 == 0) swprintf_s(off, L"%+lld h from here", rounded / 60);
    else swprintf_s(off, L"%+lld h %02lld min from here", rounded / 60, std::llabs(rounded % 60));
    std::wstring name = hit->name;
    for (size_t i = 0; i < name.size(); ++i)
        if (i == 0 || name[i - 1] == L' ') name[i] = static_cast<wchar_t>(towupper(name[i]));
    value = t;
    detail = name + L"   ·   " + d + L"   ·   " + off;
    return true;
}
}  // namespace

bool SmartConvert(const std::wstring& query, std::wstring& value, std::wstring& detail) {
    const std::wstring q = Lower(Trim(query));
    if (q.size() < 4) return false;
    return WorldTime(q, value, detail) || Bases(q, value, detail) || Units(q, value, detail);
}

namespace {
std::wstring ExtraNum(double v) {
    wchar_t b[64];
    swprintf_s(b, L"%.6g", v);
    return b;
}

// "20% of 450", "1080 px to rem", "2 rem to px" (16 px base)
bool ExtraConvertImpl(const std::wstring& q, std::wstring& value, std::wstring& detail) {
    double a = 0, b = 0;
    wchar_t unit1[8]{}, unit2[8]{};
    if (swscanf_s(q.c_str(), L"%lf%% of %lf", &a, &b) == 2) {
        value = ExtraNum(a / 100.0 * b);
        detail = ExtraNum(a) + L"% of " + ExtraNum(b) + L"   ·   Enter copies the result";
        return true;
    }
    if (swscanf_s(q.c_str(), L"%lf %7[a-z] to %7[a-z]", &a, unit1, 8, unit2, 8) == 3 ||
        swscanf_s(q.c_str(), L"%lf%7[a-z] to %7[a-z]", &a, unit1, 8, unit2, 8) == 3) {
        const std::wstring u1 = unit1, u2 = unit2;
        if (u1 == L"px" && u2 == L"rem") value = ExtraNum(a / 16.0) + L" rem";
        else if (u1 == L"rem" && u2 == L"px") value = ExtraNum(a * 16.0) + L" px";
        else if (u1 == L"px" && u2 == L"pt") value = ExtraNum(a * 0.75) + L" pt";
        else if (u1 == L"pt" && u2 == L"px") value = ExtraNum(a / 0.75) + L" px";
        else return false;
        detail = L"At 16 px per rem   ·   Enter copies the result";
        return true;
    }
    return false;
}

}
bool SmartExtraConvert(const std::wstring& query, std::wstring& value, std::wstring& detail) {
    return ExtraConvertImpl(query, value, detail);
}

