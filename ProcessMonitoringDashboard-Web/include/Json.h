#pragma once
// =============================================================================
//  Json.h - minimal self-contained JSON value type (writer + parser)
//  Supports: null, bool, number (double), string, array, object.
//  Objects preserve insertion order so API responses stay stable/readable.
//  No third-party dependencies: suitable for the OS course project.
// =============================================================================
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <utility>
#include <vector>

class Json {
public:
    enum class Type { Null, Bool, Number, String, Array, Object };

    Type type = Type::Null;
    bool boolValue = false;
    double numberValue = 0.0;
    std::string stringValue;
    std::vector<Json> arrayValue;
    std::vector<std::pair<std::string, Json>> objectValue;

    Json() = default;

    // ---- factories ----------------------------------------------------------
    static Json null() { return Json(); }
    static Json boolean(bool b) { Json j; j.type = Type::Bool; j.boolValue = b; return j; }
    static Json number(double v) { Json j; j.type = Type::Number; j.numberValue = v; return j; }
    static Json number(int v) { return number(static_cast<double>(v)); }
    static Json number(long long v) { return number(static_cast<double>(v)); }
    static Json str(std::string s) { Json j; j.type = Type::String; j.stringValue = std::move(s); return j; }
    static Json array() { Json j; j.type = Type::Array; return j; }
    static Json object() { Json j; j.type = Type::Object; return j; }

    // ---- type checks / accessors ---------------------------------------------
    bool isNull() const { return type == Type::Null; }
    bool isBool() const { return type == Type::Bool; }
    bool isNumber() const { return type == Type::Number; }
    bool isString() const { return type == Type::String; }
    bool isArray() const { return type == Type::Array; }
    bool isObject() const { return type == Type::Object; }

    double asDouble(double def = 0.0) const { return isNumber() ? numberValue : def; }
    long long asLongLong(long long def = 0) const {
        return isNumber() ? static_cast<long long>(std::llround(numberValue)) : def;
    }
    int asInt(int def = 0) const { return static_cast<int>(asLongLong(def)); }
    bool asBool(bool def = false) const {
        if (isBool()) return boolValue;
        if (isNumber()) return numberValue != 0.0;
        if (isString()) return stringValue == "true" || stringValue == "1" ||
                                 stringValue == "yes" || stringValue == "on";
        return def;
    }
    std::string asString(const std::string& def = "") const { return isString() ? stringValue : def; }

    const Json* find(const std::string& key) const {
        if (type != Type::Object) return nullptr;
        for (const auto& kv : objectValue)
            if (kv.first == key) return &kv.second;
        return nullptr;
    }

    // Inserts or overwrites key (switches the value into an object).
    Json& set(std::string key, Json value) {
        type = Type::Object;
        for (auto& kv : objectValue)
            if (kv.first == key) { kv.second = std::move(value); return kv.second; }
        objectValue.emplace_back(std::move(key), std::move(value));
        return objectValue.back().second;
    }

    Json& push(Json value) {
        type = Type::Array;
        arrayValue.push_back(std::move(value));
        return arrayValue.back();
    }

    size_t size() const {
        if (type == Type::Array) return arrayValue.size();
        if (type == Type::Object) return objectValue.size();
        return 0;
    }

    // ---- serialization ---------------------------------------------------------
    std::string dump() const {
        std::string out;
        dumpTo(out);
        return out;
    }

    void dumpTo(std::string& out) const {
        switch (type) {
            case Type::Null:   out += "null"; break;
            case Type::Bool:   out += boolValue ? "true" : "false"; break;
            case Type::Number: dumpNumber(out); break;
            case Type::String: dumpString(out, stringValue); break;
            case Type::Array:
                out += '[';
                for (size_t i = 0; i < arrayValue.size(); ++i) {
                    if (i) out += ',';
                    arrayValue[i].dumpTo(out);
                }
                out += ']';
                break;
            case Type::Object:
                out += '{';
                for (size_t i = 0; i < objectValue.size(); ++i) {
                    if (i) out += ',';
                    dumpString(out, objectValue[i].first);
                    out += ':';
                    objectValue[i].second.dumpTo(out);
                }
                out += '}';
                break;
        }
    }

    // ---- parsing -----------------------------------------------------------------
    static Json parse(const std::string& text, bool* ok = nullptr) {
        size_t pos = 0;
        bool success = true;
        skipWs(text, pos);
        Json value = parseValue(text, pos, success);
        if (success) {
            skipWs(text, pos);
            if (pos != text.size()) success = false;
        }
        if (ok) *ok = success;
        return success ? value : Json();
    }

private:
    static void dumpString(std::string& out, const std::string& s) {
        out += '"';
        for (char c : s) {
            switch (c) {
                case '"':  out += "\\\""; break;
                case '\\': out += "\\\\"; break;
                case '\n': out += "\\n";  break;
                case '\r': out += "\\r";  break;
                case '\t': out += "\\t";  break;
                case '\b': out += "\\b";  break;
                case '\f': out += "\\f";  break;
                default:
                    if (static_cast<unsigned char>(c) < 0x20) {
                        char buf[8];
                        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
                        out += buf;
                    } else {
                        out += c;
                    }
            }
        }
        out += '"';
    }

    void dumpNumber(std::string& out) const {
        double v = numberValue;
        if (std::isnan(v) || std::isinf(v)) { out += "0"; return; }
        char buf[64];
        if (std::fabs(v - std::round(v)) < 1e-9 && std::fabs(v) < 9.0e15)
            std::snprintf(buf, sizeof(buf), "%lld", static_cast<long long>(std::llround(v)));
        else
            std::snprintf(buf, sizeof(buf), "%.6g", v);
        out += buf;
    }

    static void skipWs(const std::string& s, size_t& pos) {
        while (pos < s.size() &&
               (s[pos] == ' ' || s[pos] == '\t' || s[pos] == '\n' || s[pos] == '\r'))
            ++pos;
    }

    static Json parseValue(const std::string& s, size_t& pos, bool& ok) {
        skipWs(s, pos);
        if (pos >= s.size()) { ok = false; return Json(); }
        char c = s[pos];
        if (c == '{') return parseObject(s, pos, ok);
        if (c == '[') return parseArray(s, pos, ok);
        if (c == '"') {
            Json j;
            j.type = Type::String;
            j.stringValue = parseString(s, pos, ok);
            return j;
        }
        if (c == 't' && s.compare(pos, 4, "true") == 0) { pos += 4; return Json::boolean(true); }
        if (c == 'f' && s.compare(pos, 5, "false") == 0) { pos += 5; return Json::boolean(false); }
        if (c == 'n' && s.compare(pos, 4, "null") == 0) { pos += 4; return Json::null(); }
        if (c == '-' || (c >= '0' && c <= '9')) {
            const char* begin = s.c_str() + pos;
            char* end = nullptr;
            double v = std::strtod(begin, &end);
            if (end == begin) { ok = false; return Json(); }
            pos += static_cast<size_t>(end - begin);
            Json j;
            j.type = Type::Number;
            j.numberValue = v;
            return j;
        }
        ok = false;
        return Json();
    }

    static std::string parseString(const std::string& s, size_t& pos, bool& ok) {
        std::string out;
        ++pos;  // skip opening quote
        while (pos < s.size()) {
            char c = s[pos];
            if (c == '"') { ++pos; return out; }
            if (c == '\\') {
                ++pos;
                if (pos >= s.size()) break;
                char e = s[pos++];
                switch (e) {
                    case '"':  out += '"';  break;
                    case '\\': out += '\\'; break;
                    case '/':  out += '/';  break;
                    case 'n':  out += '\n'; break;
                    case 'r':  out += '\r'; break;
                    case 't':  out += '\t'; break;
                    case 'b':  out += '\b'; break;
                    case 'f':  out += '\f'; break;
                    case 'u': {
                        if (pos + 4 > s.size()) { ok = false; return out; }
                        unsigned code = 0;
                        for (int i = 0; i < 4; ++i) {
                            char h = s[pos++];
                            code <<= 4;
                            if (h >= '0' && h <= '9') code |= static_cast<unsigned>(h - '0');
                            else if (h >= 'a' && h <= 'f') code |= static_cast<unsigned>(h - 'a' + 10);
                            else if (h >= 'A' && h <= 'F') code |= static_cast<unsigned>(h - 'A' + 10);
                            else { ok = false; return out; }
                        }
                        appendUtf8(out, code);
                        break;
                    }
                    default: ok = false; return out;
                }
            } else {
                out += c;
                ++pos;
            }
        }
        ok = false;
        return out;
    }

    static void appendUtf8(std::string& out, unsigned cp) {
        if (cp < 0x80) {
            out += static_cast<char>(cp);
        } else if (cp < 0x800) {
            out += static_cast<char>(0xC0 | (cp >> 6));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        } else {
            out += static_cast<char>(0xE0 | (cp >> 12));
            out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
            out += static_cast<char>(0x80 | (cp & 0x3F));
        }
    }

    static Json parseObject(const std::string& s, size_t& pos, bool& ok) {
        Json obj = Json::object();
        ++pos;  // consume '{'
        skipWs(s, pos);
        if (pos < s.size() && s[pos] == '}') { ++pos; return obj; }
        while (pos < s.size()) {
            skipWs(s, pos);
            if (pos >= s.size() || s[pos] != '"') { ok = false; return obj; }
            std::string key = parseString(s, pos, ok);
            if (!ok) return obj;
            skipWs(s, pos);
            if (pos >= s.size() || s[pos] != ':') { ok = false; return obj; }
            ++pos;
            Json value = parseValue(s, pos, ok);
            if (!ok) return obj;
            obj.objectValue.emplace_back(std::move(key), std::move(value));
            skipWs(s, pos);
            if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
            if (pos < s.size() && s[pos] == '}') { ++pos; return obj; }
            ok = false;
            return obj;
        }
        ok = false;
        return obj;
    }

    static Json parseArray(const std::string& s, size_t& pos, bool& ok) {
        Json arr = Json::array();
        ++pos;  // consume '['
        skipWs(s, pos);
        if (pos < s.size() && s[pos] == ']') { ++pos; return arr; }
        while (pos < s.size()) {
            Json value = parseValue(s, pos, ok);
            if (!ok) return arr;
            arr.arrayValue.push_back(std::move(value));
            skipWs(s, pos);
            if (pos < s.size() && s[pos] == ',') { ++pos; continue; }
            if (pos < s.size() && s[pos] == ']') { ++pos; return arr; }
            ok = false;
            return arr;
        }
        ok = false;
        return arr;
    }
};
