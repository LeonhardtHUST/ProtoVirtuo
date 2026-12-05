#include "json.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>

static void writeString(std::string& out, const std::string& s) {
    out += '"';
    for (unsigned char c : s) {
        switch (c) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            case '\t': out += "\\t"; break;
            default:
                if (c < 0x20) { char buf[8]; snprintf(buf, sizeof buf, "\\u%04x", c); out += buf; }
                else out += (char)c;
        }
    }
    out += '"';
}

void Json::write(std::string& out, int indent, int depth) const {
    auto nl = [&](int d) {
        if (indent < 0) return;
        out += '\n';
        out.append((size_t)(indent * d), ' ');
    };
    switch (t_) {
        case Null: out += "null"; break;
        case Bool: out += b_ ? "true" : "false"; break;
        case Number: {
            if (!std::isfinite(n_)) { out += "0"; break; }
            char buf[40];
            if (n_ == std::floor(n_) && std::fabs(n_) < 1e15) { snprintf(buf, sizeof buf, "%.0f", n_); out += buf; }
            else if (!jsonNumberText(out, n_)) {
                // A finite value always has a shortest form; keep a safe fallback.
                snprintf(buf, sizeof buf, "%.17g", n_);
                out += buf;
            }
            break;
        }
        case String: writeString(out, s_); break;
        case Array: {
            // Short arrays of scalars stay on one line (points, coordinates).
            bool flat = true;
            for (auto& v : a_) if (v.t_ == Array || v.t_ == Object) { flat = false; break; }
            out += '[';
            for (size_t i = 0; i < a_.size(); i++) {
                if (i) out += flat ? ", " : ",";
                if (!flat) nl(depth + 1);
                a_[i].write(out, indent, depth + 1);
            }
            if (!flat && !a_.empty()) nl(depth);
            out += ']';
            break;
        }
        case Object: {
            out += '{';
            for (size_t i = 0; i < o_.size(); i++) {
                if (i) out += ',';
                nl(depth + 1);
                writeString(out, o_[i].first);
                out += indent >= 0 ? ": " : ":";
                o_[i].second.write(out, indent, depth + 1);
            }
            if (!o_.empty()) nl(depth);
            out += '}';
            break;
        }
    }
}

struct JsonParser {
    const std::string& s;
    size_t p = 0;
    std::string err;

    void ws() { while (p < s.size() && (s[p] == ' ' || s[p] == '\n' || s[p] == '\r' || s[p] == '\t')) p++; }
    bool fail(const char* m) { if (err.empty()) err = std::string(m) + " at offset " + std::to_string(p); return false; }

    static void utf8(std::string& o, unsigned cp) {
        if (cp < 0x80) o += (char)cp;
        else if (cp < 0x800) { o += (char)(0xC0 | (cp >> 6)); o += (char)(0x80 | (cp & 0x3F)); }
        else if (cp < 0x10000) { o += (char)(0xE0 | (cp >> 12)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
        else { o += (char)(0xF0 | (cp >> 18)); o += (char)(0x80 | ((cp >> 12) & 0x3F)); o += (char)(0x80 | ((cp >> 6) & 0x3F)); o += (char)(0x80 | (cp & 0x3F)); }
    }

    bool str(std::string& o) {
        if (s[p] != '"') return fail("expected string");
        p++;
        while (p < s.size() && s[p] != '"') {
            char c = s[p++];
            if (c != '\\') { o += c; continue; }
            if (p >= s.size()) return fail("bad escape");
            char e = s[p++];
            switch (e) {
                case 'n': o += '\n'; break;
                case 'r': o += '\r'; break;
                case 't': o += '\t'; break;
                case 'b': o += '\b'; break;
                case 'f': o += '\f'; break;
                case 'u': {
                    if (p + 4 > s.size()) return fail("bad unicode escape");
                    unsigned cp = (unsigned)strtoul(s.substr(p, 4).c_str(), nullptr, 16);
                    p += 4;
                    if (cp >= 0xD800 && cp < 0xDC00 && p + 6 <= s.size() && s[p] == '\\' && s[p + 1] == 'u') {
                        unsigned lo = (unsigned)strtoul(s.substr(p + 2, 4).c_str(), nullptr, 16);
                        p += 6;
                        cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    }
                    utf8(o, cp);
                    break;
                }
                default: o += e;
            }
        }
        if (p >= s.size()) return fail("unterminated string");
        p++;
        return true;
    }

    bool value(Json& v, int depth) {
        if (depth > 200) return fail("nesting too deep");
        ws();
        if (p >= s.size()) return fail("unexpected end");
        char c = s[p];
        if (c == '{') {
            p++;
            v = Json::object();
            ws();
            if (p < s.size() && s[p] == '}') { p++; return true; }
            for (;;) {
                ws();
                std::string k;
                if (p >= s.size() || !str(k)) return fail("expected key");
                ws();
                if (p >= s.size() || s[p] != ':') return fail("expected ':'");
                p++;
                Json child;
                if (!value(child, depth + 1)) return false;
                v.o_.emplace_back(std::move(k), std::move(child));
                ws();
                if (p < s.size() && s[p] == ',') { p++; continue; }
                if (p < s.size() && s[p] == '}') { p++; return true; }
                return fail("expected ',' or '}'");
            }
        }
        if (c == '[') {
            p++;
            v = Json::array();
            ws();
            if (p < s.size() && s[p] == ']') { p++; return true; }
            for (;;) {
                Json child;
                if (!value(child, depth + 1)) return false;
                v.a_.push_back(std::move(child));
                ws();
                if (p < s.size() && s[p] == ',') { p++; continue; }
                if (p < s.size() && s[p] == ']') { p++; return true; }
                return fail("expected ',' or ']'");
            }
        }
        if (c == '"') { std::string o; if (!str(o)) return false; v = Json(std::move(o)); return true; }
        if (s.compare(p, 4, "true") == 0) { p += 4; v = Json(true); return true; }
        if (s.compare(p, 5, "false") == 0) { p += 5; v = Json(false); return true; }
        if (s.compare(p, 4, "null") == 0) { p += 4; v = Json(); return true; }
        const char* start = s.c_str() + p;
        char* end = nullptr;
        double d = strtod(start, &end);
        if (end == start) return fail("unexpected character");
        p += (size_t)(end - start);
        v = Json(d);
        return true;
    }
};

Json Json::parse(const std::string& text, std::string* err) {
    JsonParser jp{text, 0, {}};
    Json v;
    if (!jp.value(v, 0)) {
        if (err) *err = jp.err;
        return Json();
    }
    if (err) err->clear();
    return v;
}

#include <algorithm>
#include <charconv>
#include <set>
#include <iomanip>
#include <locale>
#include <sstream>

namespace {
// Decode one Unicode scalar; neither overlong forms nor surrogate code points
// are UTF-8. Advance only on success.
bool scalar(std::string_view s, size_t& p, unsigned& cp) {
    const unsigned first = static_cast<unsigned char>(s[p]);
    if (first < 128) { cp = first; ++p; return true; }
    const unsigned n = first < 0xc2 ? 0 : first < 0xe0 ? 2 : first < 0xf0 ? 3 : first < 0xf5 ? 4 : 0;
    if (!n || s.size() - p < n) return false;
    cp = first & (0x7f >> n);
    for (unsigned i = 1; i < n; ++i) {
        const unsigned byte = static_cast<unsigned char>(s[p+i]);
        if (byte < 0x80 || byte > 0xbf) return false;
        cp = (cp << 6) | (byte & 0x3f);
    }
    if (cp < (n == 2 ? 0x80u : n == 3 ? 0x800u : 0x10000u) || cp > 0x10ffff || (cp >= 0xd800 && cp <= 0xdfff)) return false;
    p += n;
    return true;
}

bool asciiDigit(char c) { return c >= '0' && c <= '9'; }

bool jcsString(std::string& out, std::string_view s, std::u16string* key = nullptr) {
    static constexpr char hex[] = "0123456789abcdef";
    if (!key) out += '"';
    for (size_t p = 0; p < s.size();) {
        const auto start = p;
        unsigned cp;
        if (!scalar(s, p, cp)) return false;
        if (key) {
            if (cp > 0xffff) {
                cp -= 0x10000;
                *key += static_cast<char16_t>(0xd800 + (cp >> 10));
                cp = 0xdc00 + (cp & 0x3ff);
            }
            *key += static_cast<char16_t>(cp);
        } else switch (cp) {
            case '"': out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b"; break;
            case '\f': out += "\\f"; break;
            case '\t': out += "\\t"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default:
                if (cp < 32) { out += "\\u00"; out += hex[cp >> 4]; out += hex[cp & 15]; }
                else out.append(s.substr(start, p-start));
        }
    }
    if (!key) out += '"';
    return true;
}

// C++17 includes floating charconv, but older libc++/WASM standard libraries
// implemented only the integer overloads. Keep a locale-independent fallback
// for those toolchains rather than bringing in a new runtime dependency.
#ifndef PV_JSON_PORTABLE_FLOAT_CONVERSION
template<class Float>
auto parseFloat(const char* begin, const char* end, Float& out, int)
    -> decltype(std::from_chars(begin,end,out,std::chars_format::general)) {
    return std::from_chars(begin,end,out,std::chars_format::general);
}
#endif
[[maybe_unused]] std::from_chars_result parseFloat(const char* begin, const char* end, double& out, long) {
    std::istringstream in{std::string(begin,end)};
    in.imbue(std::locale::classic());
    in >> out;
    if (in.fail()) return {end,std::errc::result_out_of_range};
    return {end,{}}; // caller has already checked the complete JSON number grammar
}

#ifndef PV_JSON_PORTABLE_FLOAT_CONVERSION
template<class Float>
auto shortestScientific(char* begin, char* end, Float value, int)
    -> decltype(std::to_chars(begin,end,value,std::chars_format::scientific)) {
    return std::to_chars(begin,end,value,std::chars_format::scientific);
}
#endif
[[maybe_unused]] std::to_chars_result shortestScientific(char* begin, char* end, double value, long) {
    auto fits = [&](const std::string& s) {
        double roundtrip = 0;
        return parseFloat(s.data(),s.data()+s.size(),roundtrip,0).ec == std::errc{} && roundtrip == value;
    };
    auto copy = [&](const std::string& s) -> std::to_chars_result {
        if (end-begin < static_cast<std::ptrdiff_t>(s.size())) return {end,std::errc::value_too_large};
        return {std::copy(s.begin(),s.end(),begin),{}};
    };
    for (int precision = 1; precision <= 17; ++precision) {
        std::ostringstream out;
        out.imbue(std::locale::classic());
        out << std::scientific << std::setprecision(precision-1) << value;
        const auto s = out.str();
        if (fits(s)) return copy(s);
        const auto e = s.find('e');
        const int exponent = std::stoi(s.substr(e+1));
        uint64_t digits = 0;
        for (size_t i=0;i<e;++i) if (s[i] != '.') digits = digits*10 + s[i]-'0';
        // At a power of two the roundtrip interval can be asymmetric. If
        // nearest at this precision misses it, try the adjacent decimals.
        for (const auto n : {digits-1,digits+1}) if (n) {
            std::string alt = std::to_string(n);
            const auto power = exponent - (precision-1) + static_cast<int>(alt.size()) - 1;
            if (alt.size() > 1) alt.insert(1,1,'.');
            alt += "e" + std::to_string(power);
            if (fits(alt)) return copy(alt);
        }
    }
    return {end,std::errc::value_too_large};
}

bool jcsNumber(std::string& out, double d) {
    if (!std::isfinite(d)) return false;
    if (d == 0) { out += '0'; return true; }
    if (d < 0) { out += '-'; d = -d; }
    char buf[32];
    // Shortest round-trippable significand, closest with ties-to-even. Apply
    // ECMAScript's decimal/exponential cutoffs independently of printf/locale.
    const auto r = shortestScientific(buf, buf + sizeof buf, d, 0);
    if (r.ec != std::errc{}) return false;
    const char* e = std::find(buf, r.ptr, 'e');
    if (e == r.ptr) return false;
    const char* ep = e + 1;
    int exp = 0;
    if (*ep == '+') ++ep;
    if (std::from_chars(ep, static_cast<const char*>(r.ptr), exp).ec != std::errc{}) return false;
    std::string digits;
    for (const char* c = buf; c != e; ++c) if (*c != '.') digits += *c;
    while (digits.size() > 1 && digits.back() == '0') digits.pop_back();
    if (exp < -6 || exp >= 21) {
        out += digits[0];
        if (digits.size() > 1) { out += '.'; out += digits.substr(1); }
        out += 'e';
        if (exp >= 0) out += '+';
        out += std::to_string(exp);
    } else if (exp < 0) {
        out += "0.";
        out.append(-1-exp, '0');
        out += digits;
    } else {
        const auto n = static_cast<size_t>(exp+1);
        out.append(digits, 0, n);
        if (n > digits.size()) out.append(n-digits.size(), '0');
        else if (n < digits.size()) { out += '.'; out.append(digits, n, std::string::npos); }
    }
    return true;
}

bool canonical(const Json& j, std::string& out, unsigned depth) {
    switch (j.type()) {
        case Json::Null: out += "null"; return true;
        case Json::Bool: out += j.boolean() ? "true" : "false"; return true;
        case Json::Number: return jcsNumber(out, j.num());
        case Json::String: return jcsString(out, j.str());
        case Json::Array:
            if (depth == 64) return false;
            out += '[';
            for (const auto& v : j.items()) {
                if (&v != &j.items().front()) out += ',';
                if (!canonical(v, out, depth+1)) return false;
            }
            out += ']';
            return true;
        case Json::Object: {
            if (depth == 64) return false;
            using Member = std::pair<std::string, Json>;
            std::vector<std::pair<std::u16string, const Member*>> sorted;
            sorted.reserve(j.size());
            for (const auto& m : j.members()) {
                sorted.emplace_back(std::u16string{}, &m);
                if (!jcsString(out, m.first, &sorted.back().first)) return false;
            }
            std::sort(sorted.begin(), sorted.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
            out += '{';
            for (size_t i = 0; i < sorted.size(); ++i) {
                if (i) {
                    if (sorted[i-1].first == sorted[i].first) return false;
                    out += ',';
                }
                const auto& m = *sorted[i].second;
                jcsString(out, m.first);
                out += ':';
                if (!canonical(m.second, out, depth+1)) return false;
            }
            out += '}';
            return true;
        }
    }
    return false;
}
} // namespace

bool jsonNumberText(std::string& out, double value) { return jcsNumber(out, value); }

struct StrictJsonParser {
    std::string_view s;
    StrictJsonError& error;
    size_t p = 0;
    std::string pointer;

    bool fail(const char* code) { error = {code, pointer, p}; return false; }
    char peek() const { return p < s.size() ? s[p] : '\0'; }
    bool take(char c) { if (peek() != c) return false; ++p; return true; }
    void ws() { while (peek() == ' ' || peek() == '\n' || peek() == '\r' || peek() == '\t') ++p; }
    void at(std::string_view key) {
        pointer += '/';
        for (char c : key) {
            if (c == '~') pointer += "~0";
            else if (c == '/') pointer += "~1";
            else pointer += c;
        }
    }
    bool hex4(unsigned& cp) {
        cp = 0;
        for (unsigned i = 0; i < 4; ++i) {
            const char c = peek();
            const int n = asciiDigit(c) ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (n < 0) return fail("JSON_ESCAPE");
            cp = (cp << 4) | static_cast<unsigned>(n);
            ++p;
        }
        return true;
    }
    bool str(std::string& out) {
        if (!take('"')) return fail("JSON_SYNTAX");
        while (p < s.size()) {
            if (take('"')) return true;
            if (take('\\')) {
                const char e = peek();
                if (!e) return fail("JSON_ESCAPE");
                ++p;
                switch (e) {
                    case '"': case '\\': case '/': out += e; break;
                    case 'b': out += '\b'; break;
                    case 'f': out += '\f'; break;
                    case 'n': out += '\n'; break;
                    case 'r': out += '\r'; break;
                    case 't': out += '\t'; break;
                    case 'u': {
                        unsigned cp;
                        if (!hex4(cp)) return false;
                        if (cp >= 0xd800 && cp < 0xdc00) {
                            unsigned lo;
                            if (!take('\\') || !take('u')) return fail("JSON_SURROGATE");
                            if (!hex4(lo)) return false;
                            if (lo < 0xdc00 || lo > 0xdfff) return fail("JSON_SURROGATE");
                            cp = 0x10000 + ((cp - 0xd800) << 10) + lo - 0xdc00;
                        } else if (cp >= 0xdc00 && cp <= 0xdfff) return fail("JSON_SURROGATE");
                        JsonParser::utf8(out, cp);
                        break;
                    }
                    default: return fail("JSON_ESCAPE");
                }
            } else {
                const auto start = p;
                unsigned cp;
                if (!scalar(s, p, cp)) return fail("JSON_UTF8");
                if (cp < 32) return fail("JSON_CONTROL");
                out.append(s.substr(start, p-start));
            }
        }
        return fail("JSON_SYNTAX");
    }
    bool number(Json& out) {
        const auto start = p;
        take('-');
        const auto digitsStart = p;
        if (!asciiDigit(peek())) return fail("JSON_SYNTAX");
        if (take('0')) {
            if (asciiDigit(peek())) return fail("JSON_NUMBER");
        } else while (asciiDigit(peek())) ++p;
        const auto fracStart = p;
        if (take('.')) {
            if (!asciiDigit(peek())) return fail("JSON_NUMBER");
            while (asciiDigit(peek())) ++p;
        }
        const auto endDigits = p;
        int64_t exponent = 0;
        if (take('e') || take('E')) {
            const bool neg = take('-');
            if (!neg) take('+');
            if (!asciiDigit(peek())) return fail("JSON_NUMBER");
            // Saturate beyond the longest possible offset in this input.
            while (asciiDigit(peek())) {
                if (exponent <= static_cast<int64_t>(s.size()) + 400) exponent = exponent * 10 + peek() - '0';
                ++p;
            }
            if (neg) exponent = -exponent;
        }
        int64_t n = 0, first = -1, last = -1;
        for (auto i = digitsStart; i != endDigits; ++i) {
            if (s[i] == '.') continue;
            if (s[i] != '0') { if (first < 0) first = n; last = n; }
            ++n;
        }
        const auto decimal = static_cast<int64_t>(fracStart-digitsStart) + exponent;
        double d = 0;
        if (first >= 0) {
            const auto r = parseFloat(s.data()+start, s.data()+p, d, 0);
            // A nonzero token can round to zero by binary64 underflow.
            if (r.ec == std::errc::result_out_of_range && decimal <= first) d = s[start] == '-' ? -0.0 : 0.0;
            else if (r.ec != std::errc{} || r.ptr != s.data()+p || !std::isfinite(d)) return fail("JSON_NUMBER_RANGE");
        } else if (s[start] == '-') d = -0.0;
        out = Json(d);
        out.exactIntegerToken_ = first < 0 || last < decimal;
        return true;
    }
    bool value(Json& out, unsigned depth) {
        ws();
        if (peek() == '{' || peek() == '[') {
            if (depth == 64) return fail("JSON_DEPTH");
            const bool object = take('{');
            if (!object) take('[');
            const char end = object ? '}' : ']';
            out = object ? Json::object() : Json::array();
            std::set<std::string> keys;
            ws();
            if (take(end)) return true;
            for (;;) {
                ws();
                const auto old = pointer.size();
                std::string key;
                if (object) {
                    if (!str(key)) return false;
                    at(key);
                    if (!keys.insert(key).second) return fail("JSON_DUPLICATE_KEY");
                    ws();
                    if (!take(':')) return fail("JSON_SYNTAX");
                } else at(std::to_string(out.size()));
                Json child;
                if (!value(child, depth+1)) return false;
                if (object) out.o_.emplace_back(std::move(key), std::move(child));
                else out.a_.push_back(std::move(child));
                pointer.resize(old);
                ws();
                if (take(end)) return true;
                if (!take(',')) return fail("JSON_SYNTAX");
            }
        }
        if (peek() == '"') { std::string text; if (!str(text)) return false; out = Json(std::move(text)); return true; }
        if (s.substr(p, 4) == "true") { p += 4; out = Json(true); return true; }
        if (s.substr(p, 5) == "false") { p += 5; out = Json(false); return true; }
        if (s.substr(p, 4) == "null") { p += 4; out = Json(); return true; }
        return number(out);
    }
};

bool Json::parseStrict(std::string_view text, Json& out, StrictJsonError& error, size_t maxBytes) {
    error = {};
    if (text.size() > maxBytes) { error = {"RESOURCE_BYTES_LIMIT", "", maxBytes}; return false; }
    StrictJsonParser parser{text, error, 0, {}};
    Json candidate;
    if (!parser.value(candidate, 0)) return false;
    parser.ws();
    if (parser.p != text.size()) return parser.fail("JSON_TRAILING_DATA");
    out = std::move(candidate);
    return true;
}

bool Json::exactSafeInteger() const {
    return isNumber() && exactIntegerToken_ && std::abs(n_) <= 9007199254740991.0 && std::trunc(n_) == n_;
}

bool Json::canonicalize(std::string& out) const {
    std::string candidate;
    if (!canonical(*this, candidate, 0)) return false;
    out = std::move(candidate);
    return true;
}

void Json::erase(const char* key) {
    if (t_ != Object) return;
    o_.erase(std::remove_if(o_.begin(), o_.end(), [&](const auto& kv) { return kv.first == key; }), o_.end());
}

Json* Json::findMember(std::string_view key) {
    if (t_ == Object) for (auto& kv : o_) if (kv.first == key) return &kv.second;
    return nullptr;
}
