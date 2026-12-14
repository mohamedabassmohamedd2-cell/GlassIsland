#include "LiveJson.h"

#include <cmath>
#include <cstdlib>
#include <string_view>

namespace {
class Reader {
public:
    explicit Reader(std::string_view input) : input_(input) {}

    bool Parse(LiveJson::Object& output) {
        LiveJson::Object parsed;
        Space();
        if (!Take('{')) return false;
        Space();
        if (!Take('}')) {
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
                } else if (input_.substr(pos_, 4) == "true") {
                    pos_ += 4;
                    parsed.booleans[std::move(key)] = true;
                } else if (input_.substr(pos_, 5) == "false") {
                    pos_ += 5;
                    parsed.booleans[std::move(key)] = false;
                } else if (input_.substr(pos_, 4) == "null") {
                    pos_ += 4;
                } else if (input_[pos_] == '-' || Digit(input_[pos_])) {
                    double value = 0;
                    if (!Number(value)) return false;
                    parsed.numbers[std::move(key)] = value;
                } else if (!Value(0)) {
                    return false;
                }
                Space();
                if (Take('}')) break;
                if (!Take(',')) return false;
                Space();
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
                if (!Value(depth + 1)) return false;
                Space();
                if (Take(']')) return true;
                if (!Take(',')) return false;
                Space();
            }
        }
        if (input_.substr(pos_, 4) == "true") { pos_ += 4; return true; }
        if (input_.substr(pos_, 5) == "false") { pos_ += 5; return true; }
        if (input_.substr(pos_, 4) == "null") { pos_ += 4; return true; }
        double ignored;
        return Number(ignored);
    }

    std::string_view input_;
    size_t pos_ = 0;
};
}

bool LiveJson::ParseObject(const std::string& input, Object& output) {
    return Reader(input).Parse(output);
}
