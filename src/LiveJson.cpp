#include "LiveJson.h"

#include <cmath>
#include <cstdlib>
#include <string_view>

namespace {
class Reader {
public:
    explicit Reader(std::string_view input) : input_(input) {}

    bool ParseRootObject(LiveJson::Object& output) {
        LiveJson::Object parsed;
        Space();
        if (!ObjectBody(parsed, 0)) return false;
        Space();
        if (pos_ != input_.size()) return false;
        output = std::move(parsed);
        return true;
    }

    bool ParseRootArray(std::vector<LiveJson::Object>& output) {
        std::vector<LiveJson::Object> parsed;
        Space();
        if (!Take('[')) return false;
        Space();
        if (!Take(']')) {
            for (;;) {
                Space();
                if (pos_ >= input_.size()) return false;
                if (input_[pos_] == '{') {
                    LiveJson::Object item;
                    if (!ObjectBody(item, 1)) return false;
                    parsed.push_back(std::move(item));
                } else if (!Value(1)) {
                    return false;
                }
                Space();
                if (Take(']')) break;
                if (!Take(',')) return false;
            }
        }
        Space();
        if (pos_ != input_.size()) return false;
        output = std::move(parsed);
        return true;
    }

private:
    static bool Digit(char c) { return c >= '0' && c <= '9'; }
    void Space() {
        while (pos_ < input_.size() && (input_[pos_] == ' ' || input_[pos_] == '\t' || input_[pos_] == '\r' || input_[pos_] == '\n')) ++pos_;
    }
    bool Take(char c) {
        if (pos_ >= input_.size() || input_[pos_] != c) return false;
        ++pos_;
        return true;
    }
    bool TakeKeyword(std::string_view kw) {
        if (input_.substr(pos_, kw.size()) != kw) return false;
        const size_t after = pos_ + kw.size();
        if (after < input_.size()) {
            const char c = input_[after];
            if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || Digit(c) || c == '_') return false;
        }
        pos_ = after;
        return true;
    }
    bool ObjectBody(LiveJson::Object& parsed, unsigned depth) {
        if (depth > 16 || !Take('{')) return false;
        Space();
        if (Take('}')) return true;
        for (;;) {
            std::string key;
            if (!String(key)) return false;
            Space();
            if (!Take(':')) return false;
            Space();
            if (pos_ >= input_.size()) return false;
            if (input_[pos_] == '"') {
                std::string value;
                if (!String(value)) return false;
                parsed.strings[std::move(key)] = std::move(value);
            } else if (TakeKeyword("true")) {
                parsed.booleans[std::move(key)] = true;
            } else if (TakeKeyword("false")) {
                parsed.booleans[std::move(key)] = false;
            } else if (TakeKeyword("null")) {
                // null leaves field unset
            } else if (input_[pos_] == '-' || Digit(input_[pos_])) {
                double value = 0;
                if (!Number(value)) return false;
                parsed.numbers[std::move(key)] = value;
            } else if (input_[pos_] == '{') {
                LiveJson::Object child;
                if (!ObjectBody(child, depth + 1)) return false;
                parsed.objects[std::move(key)] = std::move(child);
            } else if (input_[pos_] == '[') {
                if (!ArrayField(parsed, key, depth + 1)) return false;
            } else {
                return false;
            }
            Space();
            if (Take('}')) return true;
            if (!Take(',')) return false;
            Space();
        }
    }
    bool ArrayField(LiveJson::Object& parsed, const std::string& key, unsigned depth) {
        if (depth > 16 || !Take('[')) return false;
        Space();
        if (Take(']')) return true;
        std::vector<std::string> strs;
        std::vector<double> nums;
        bool allStr = true, allNum = true;
        for (;;) {
            Space();
            if (pos_ >= input_.size()) return false;
            if (input_[pos_] == '"') {
                std::string s;
                if (!String(s)) return false;
                if (allStr) strs.push_back(std::move(s));
                allNum = false;
            } else if (input_[pos_] == '-' || Digit(input_[pos_])) {
                double n = 0;
                if (!Number(n)) return false;
                if (allNum) nums.push_back(n);
                allStr = false;
            } else if (TakeKeyword("null")) {
                if (allStr) strs.emplace_back();
                if (allNum) nums.push_back(0.0);
            } else {
                allStr = false;
                allNum = false;
                if (!Value(depth + 1)) return false;
            }
            Space();
            if (Take(']')) break;
            if (!Take(',')) return false;
        }
        if (allStr && !strs.empty()) parsed.stringArrays[key] = std::move(strs);
        if (allNum && !nums.empty()) parsed.numberArrays[key] = std::move(nums);
        return true;
    }
    bool Hex4(unsigned& value) {
        if (pos_ + 4 > input_.size()) return false;
        value = 0;
        for (int n = 0; n < 4; ++n) {
            const char c = input_[pos_++];
            unsigned d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return false;
            value = (value << 4) | d;
        }
        return true;
    }
    static void Utf8(unsigned cp, std::string& out) {
        if (cp < 0x80) out.push_back(static_cast<char>(cp));
        else if (cp < 0x800) {
            out.push_back(static_cast<char>(0xC0 | (cp >> 6)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else if (cp < 0x10000) {
            out.push_back(static_cast<char>(0xE0 | (cp >> 12)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        } else {
            out.push_back(static_cast<char>(0xF0 | (cp >> 18)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 12) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | ((cp >> 6) & 0x3F)));
            out.push_back(static_cast<char>(0x80 | (cp & 0x3F)));
        }
    }
    bool String(std::string& out) {
        if (!Take('"')) return false;
        while (pos_ < input_.size()) {
            const unsigned char c = static_cast<unsigned char>(input_[pos_++]);
            if (c == '"') return true;
            if (c < 0x20) return false;
            if (c != '\\') { out.push_back(static_cast<char>(c)); continue; }
            if (pos_ >= input_.size()) return false;
            switch (input_[pos_++]) {
            case '"': out.push_back('"'); break;
            case '\\': out.push_back('\\'); break;
            case '/': out.push_back('/'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'n': out.push_back('\n'); break;
            case 'r': out.push_back('\r'); break;
            case 't': out.push_back('\t'); break;
            case 'u': {
                unsigned cp;
                if (!Hex4(cp)) return false;
                if (cp >= 0xD800 && cp <= 0xDBFF) {
                    if (pos_ + 2 > input_.size() || input_[pos_] != '\\' || input_[pos_ + 1] != 'u') return false;
                    pos_ += 2;
                    unsigned low;
                    if (!Hex4(low) || low < 0xDC00 || low > 0xDFFF) return false;
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (low - 0xDC00);
                } else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
                Utf8(cp, out);
                break;
            }
            default: return false;
            }
        }
        return false;
    }
    bool Number(double& value) {
        const size_t start = pos_;
        if (pos_ < input_.size() && input_[pos_] == '-') ++pos_;
        if (pos_ >= input_.size()) return false;
        if (input_[pos_] == '0') ++pos_;
        else {
            if (input_[pos_] < '1' || input_[pos_] > '9') return false;
            while (pos_ < input_.size() && Digit(input_[pos_])) ++pos_;
        }
        if (pos_ < input_.size() && input_[pos_] == '.') {
            ++pos_;
            const size_t digits = pos_;
            while (pos_ < input_.size() && Digit(input_[pos_])) ++pos_;
            if (digits == pos_) return false;
        }
        if (pos_ < input_.size() && (input_[pos_] == 'e' || input_[pos_] == 'E')) {
            ++pos_;
            if (pos_ < input_.size() && (input_[pos_] == '+' || input_[pos_] == '-')) ++pos_;
            const size_t digits = pos_;
            while (pos_ < input_.size() && Digit(input_[pos_])) ++pos_;
            if (digits == pos_) return false;
        }
        const std::string token(input_.substr(start, pos_ - start));
        char* end = nullptr;
        value = std::strtod(token.c_str(), &end);
        return end == token.c_str() + token.size() && std::isfinite(value);
    }
    bool Value(unsigned depth) {
        if (depth > 16 || pos_ >= input_.size()) return false;
        if (input_[pos_] == '"') { std::string ignored; return String(ignored); }
        if (input_[pos_] == '{') {
            ++pos_;
            Space();
            if (Take('}')) return true;
            for (;;) {
                std::string key;
                if (!String(key)) return false;
                Space();
                if (!Take(':')) return false;
                Space();
                if (!Value(depth + 1)) return false;
                Space();
                if (Take('}')) return true;
                if (!Take(',')) return false;
                Space();
            }
        }
        if (input_[pos_] == '[') {
            ++pos_;
            Space();
            if (Take(']')) return true;
            for (;;) {
                Space();
                if (!Value(depth + 1)) return false;
                Space();
                if (Take(']')) return true;
                if (!Take(',')) return false;
            }
        }
        if (TakeKeyword("true") || TakeKeyword("false") || TakeKeyword("null")) return true;
        double ignored;
        return Number(ignored);
    }

    std::string_view input_;
    size_t pos_ = 0;
};
}

bool LiveJson::ParseObject(const std::string& input, Object& output) {
    return Reader(input).ParseRootObject(output);
}

bool LiveJson::ParseArray(const std::string& input, std::vector<Object>& output) {
    return Reader(input).ParseRootArray(output);
}
