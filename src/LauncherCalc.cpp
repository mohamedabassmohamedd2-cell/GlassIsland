#include "LauncherCalc.h"
#include <cmath>
#include <cwctype>

namespace LauncherCalc {// --------------------------------------------------------------- calculator
struct Calc {
    const wchar_t* p;
    bool ok = true;
    int ops = 0;
    void Ws() {
        while (*p == L' ') ++p;
    }
    double Expr() {
        double v = Term();
        for (;;) {
            Ws();
            if (*p == L'+') { ++p; ++ops; v += Term(); }
            else if (*p == L'-') { ++p; ++ops; v -= Term(); }
            else return v;
        }
    }
    double Term() {
        double v = Pow();
        for (;;) {
            Ws();
            const wchar_t c = *p;
            if (c == L'*' || c == L'x' || c == L'X' || c == 0x00D7) { ++p; ++ops; v *= Pow(); }
            else if (c == L'/' || c == 0x00F7) { ++p; ++ops; v /= Pow(); }
            else if (c == L'%') { ++p; ++ops; v = std::fmod(v, Pow()); }
            else return v;
        }
    }
    double Pow() {
        const double b = Unary();
        Ws();
        if (*p == L'^') {
            ++p;
            ++ops;
            return std::pow(b, Pow());
        }
        return b;
    }
    double Unary() {
        Ws();
        if (*p == L'-') { ++p; return -Unary(); }
        if (*p == L'+') { ++p; return Unary(); }
        return Primary();
    }
    double Primary() {
        Ws();
        if (*p == L'(') {
            ++p;
            const double v = Expr();
            Ws();
            if (*p == L')') ++p;  // a missing ")" at the end is forgiven while typing
            else if (*p) ok = false;
            return v;
        }
        if (iswdigit(*p) || *p == L'.') {
            wchar_t* end = nullptr;
            const double v = wcstod(p, &end);
            if (end == p) ok = false;
            p = end;
            return v;
        }
        if (iswalpha(*p)) {
            std::wstring name;
            while (iswalpha(*p)) name += static_cast<wchar_t>(towlower(*p++));
            if (name == L"pi") return 3.14159265358979323846;
            if (name == L"e") return 2.71828182845904523536;
            Ws();
            if (*p != L'(') {
                ok = false;
                return 0;
            }
            ++p;
            const double a = Expr();
            Ws();
            if (*p == L')') ++p;
            ++ops;
            if (name == L"sqrt") return std::sqrt(a);
            if (name == L"sin") return std::sin(a);
            if (name == L"cos") return std::cos(a);
            if (name == L"tan") return std::tan(a);
            if (name == L"ln") return std::log(a);
            if (name == L"log") return std::log10(a);
            if (name == L"abs") return std::fabs(a);
            if (name == L"round") return std::round(a);
            ok = false;
            return 0;
        }
        ok = false;
        return 0;
    }
};

bool Evaluate(const std::wstring& q, std::wstring& out) {
    if (q.find_first_of(L"0123456789") == std::wstring::npos) return false;
    Calc c{q.c_str()};
    const double v = c.Expr();
    c.Ws();
    if (!c.ok || *c.p || c.ops == 0 || !std::isfinite(v)) return false;
    wchar_t buf[64];
    if (std::fabs(v) < 1e15 && std::fabs(v - std::round(v)) < 1e-9)
        swprintf_s(buf, L"%.0f", std::round(v));
    else
        swprintf_s(buf, L"%.10g", v);
    out = buf;
    return true;
}


}  // namespace LauncherCalc

