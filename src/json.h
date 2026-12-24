// json.h — minimal JSON parser + writer (header-only, C++17, no dependencies).
// UTF-8 strings; full JSON grammar incl. \uXXXX escapes + surrogate pairs.
// Used by MEQUAVAMP's file-based agent command protocol. Written to be small,
// dependency-free, and easy to test headlessly (test_json.cpp).
#pragma once
#include <string>
#include <vector>
#include <memory>
#include <cstdint>
#include <cstdio>
#include <cmath>

namespace mj {

struct Value;
using Ptr = std::shared_ptr<Value>;

struct Value {
    enum Type { Null, Bool, Num, Str, Arr, Obj } type = Null;
    bool b = false;
    double num = 0.0;
    std::string str;
    std::vector<Ptr> arr;                       // array elements
    std::vector<std::pair<std::string, Ptr>> obj; // members, insertion-ordered

    bool isNull() const { return type == Null; }
    bool isObj()  const { return type == Obj; }
    bool isArr()  const { return type == Arr; }
    bool isStr()  const { return type == Str; }
    bool isNum()  const { return type == Num; }

    // --- object helpers ---
    void set(const std::string& k, Ptr v) {
        for (auto& kv : obj) if (kv.first == k) { kv.second = v; return; }
        obj.emplace_back(k, std::move(v));
    }
    const Ptr* find(const std::string& k) const {
        for (auto& kv : obj) if (kv.first == k) return &kv.second;
        return nullptr;
    }
    std::string getS(const std::string& k, const std::string& def = "") const {
        const Ptr* p = find(k);
        return (p && (*p)->type == Str) ? (*p)->str : def;
    }
    double getN(const std::string& k, double def = 0.0) const {
        const Ptr* p = find(k);
        return (p && (*p)->type == Num) ? (*p)->num : def;
    }
    bool getB(const std::string& k, bool def = false) const {
        const Ptr* p = find(k);
        return (p && (*p)->type == Bool) ? (*p)->b : def;
    }
    // array helper: element as object (or null)
    Ptr getItem(size_t i) const { return i < arr.size() ? arr[i] : nullptr; }

    void push(Ptr v) { arr.push_back(std::move(v)); }
};

// ---------------------------------------------------------------- builders
inline Ptr obj()    { auto v = std::make_shared<Value>(); v->type = Value::Obj; return v; }
inline Ptr arr()    { auto v = std::make_shared<Value>(); v->type = Value::Arr; return v; }
inline Ptr boolean(bool b) { auto v = std::make_shared<Value>(); v->type = Value::Bool; v->b = b; return v; }
inline Ptr number(double n){ auto v = std::make_shared<Value>(); v->type = Value::Num;  v->num = n; return v; }
inline Ptr string(const std::string& s) { auto v = std::make_shared<Value>(); v->type = Value::Str; v->str = s; return v; }
inline Ptr nullv()  { return std::make_shared<Value>(); }

// ---------------------------------------------------------------- helpers
inline void appendUtf8(std::string& out, unsigned cp) {
    if (cp <= 0x7F) {
        out.push_back((char)cp);
    } else if (cp <= 0x7FF) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp <= 0xFFFF) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

inline void dumpString(const std::string& s, std::string& out) {
    out.push_back('"');
    for (unsigned char c : s) {
        switch (c) {
            case '"':  out += "\\\""; break;
            case '\\': out += "\\\\"; break;
            case '\b': out += "\\b";  break;
            case '\f': out += "\\f";  break;
            case '\n': out += "\\n";  break;
            case '\r': out += "\\r";  break;
            case '\t': out += "\\t";  break;
            default:
                if (c < 0x20) { char buf[8]; snprintf(buf, sizeof(buf), "\\u%04x", c); out += buf; }
                else out.push_back((char)c);
        }
    }
    out.push_back('"');
}

inline void dumpNumber(double n, std::string& out) {
    if (std::isnan(n) || std::isinf(n)) { out += "null"; return; }
    if (n == (double)(long long)n && n > -1e15 && n < 1e15) {
        char buf[32]; snprintf(buf, sizeof(buf), "%lld", (long long)n); out += buf;
    } else {
        char buf[40]; snprintf(buf, sizeof(buf), "%.10g", n); out += buf;
    }
}

inline void dumpIndent(std::string& out, int indent, int depth) {
    if (indent >= 0) { out.push_back('\n'); for (int i = 0; i < indent * depth; i++) out.push_back(' '); }
}

inline void dump(const Value& v, std::string& out, int indent, int depth) {
    switch (v.type) {
        case Value::Null: out += "null"; break;
        case Value::Bool: out += v.b ? "true" : "false"; break;
        case Value::Num:  dumpNumber(v.num, out); break;
        case Value::Str:  dumpString(v.str, out); break;
        case Value::Arr: {
            if (v.arr.empty()) { out += "[]"; break; }
            out.push_back('[');
            bool first = true;
            for (auto& e : v.arr) {
                if (!first) out.push_back(',');
                first = false;
                dumpIndent(out, indent, depth + 1);
                dump(*e, out, indent, depth + 1);
            }
            dumpIndent(out, indent, depth);
            out.push_back(']');
            break;
        }
        case Value::Obj: {
            if (v.obj.empty()) { out += "{}"; break; }
            out.push_back('{');
            bool first = true;
            for (auto& kv : v.obj) {
                if (!first) out.push_back(',');
                first = false;
                dumpIndent(out, indent, depth + 1);
                dumpString(kv.first, out);
                out.push_back(':');
                if (indent >= 0) out.push_back(' ');
                dump(*kv.second, out, indent, depth + 1);
            }
            dumpIndent(out, indent, depth);
            out.push_back('}');
            break;
        }
    }
}

inline std::string dump(const Value& v, int indent = -1) {
    std::string out;
    dump(v, out, indent, 0);
    return out;
}

inline std::string dump(const Ptr& v, int indent = -1) {
    return v ? dump(*v, indent) : std::string("null");
}

// ---------------------------------------------------------------- parser
struct Parser {
    const std::string& s;
    size_t i = 0;
    std::string err;
    explicit Parser(const std::string& t) : s(t) {}

    bool fail(const std::string& m) {
        if (err.empty()) err = m + " (at offset " + std::to_string(i) + ")";
        return false;
    }
    void ws() { while (i < s.size()) { char c = s[i]; if (c==' '||c=='\t'||c=='\n'||c=='\r') i++; else break; } }
    bool eat(char c) { ws(); if (i < s.size() && s[i] == c) { i++; return true; } return false; }
    bool literal(const char* lit) {
        size_t n = 0; while (lit[n]) n++;
        if (s.compare(i, n, lit) == 0) { i += n; return true; }
        return false;
    }
    int hex4(unsigned& out) {
        if (i + 4 > s.size()) return 0;
        unsigned v = 0;
        for (int k = 0; k < 4; k++) {
            char c = s[i + k]; unsigned d;
            if (c >= '0' && c <= '9') d = c - '0';
            else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
            else if (c >= 'A' && c <= 'F') d = c - 'A' + 10;
            else return 0;
            v = v * 16 + d;
        }
        i += 4; out = v; return 1;
    }

    bool parseValue(Ptr& out) {
        ws();
        if (i >= s.size()) return fail("unexpected end of input");
        char c = s[i];
        if (c == '{') return parseObject(out);
        if (c == '[') return parseArray(out);
        if (c == '"') { out = std::make_shared<Value>(); out->type = Value::Str; return parseStringRaw(out->str); }
        if (c == 't') { if (literal("true"))  { out = boolean(true);  return true; } return fail("invalid literal"); }
        if (c == 'f') { if (literal("false")) { out = boolean(false); return true; } return fail("invalid literal"); }
        if (c == 'n') { if (literal("null"))  { out = nullv();        return true; } return fail("invalid literal"); }
        if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
        return fail("unexpected character");
    }

    bool parseObject(Ptr& out) {
        out = obj();                       // type Obj
        i++;                               // consume '{'
        ws();
        if (eat('}')) return true;
        while (true) {
            ws();
            if (i >= s.size() || s[i] != '"') return fail("expected object key");
            std::string key;
            { auto v = std::make_shared<Value>(); if (!parseStringRaw(key)) return false; }
            ws();
            if (!eat(':')) return fail("expected ':'");
            Ptr val;
            if (!parseValue(val)) return false;
            out->set(key, val);
            ws();
            if (eat(',')) continue;
            if (eat('}')) return true;
            return fail("expected ',' or '}'");
        }
    }

    bool parseArray(Ptr& out) {
        out = arr();                       // type Arr
        i++;                               // consume '['
        ws();
        if (eat(']')) return true;
        while (true) {
            Ptr val;
            if (!parseValue(val)) return false;
            out->push(val);
            ws();
            if (eat(',')) continue;
            if (eat(']')) return true;
            return fail("expected ',' or ']'");
        }
    }

    bool parseStringRaw(std::string& out) {
        if (s[i] != '"') return fail("expected string");
        i++;
        while (true) {
            if (i >= s.size()) return fail("unterminated string");
            char c = s[i];
            if (c == '"') { i++; return true; }
            if (c == '\\') {
                i++;
                if (i >= s.size()) return fail("unterminated escape");
                char e = s[i];
                switch (e) {
                    case '"':  out.push_back('"');  i++; break;
                    case '\\': out.push_back('\\'); i++; break;
                    case '/':  out.push_back('/');  i++; break;
                    case 'b':  out.push_back('\b'); i++; break;
                    case 'f':  out.push_back('\f'); i++; break;
                    case 'n':  out.push_back('\n'); i++; break;
                    case 'r':  out.push_back('\r'); i++; break;
                    case 't':  out.push_back('\t'); i++; break;
                    case 'u': {
                        i++;
                        unsigned cp = 0;
                        if (!hex4(cp)) return fail("bad \\u escape");
                        if (cp >= 0xD800 && cp <= 0xDBFF) {          // high surrogate
                            if (i + 1 < s.size() && s[i] == '\\' && s[i+1] == 'u') {
                                size_t save = i;
                                i += 2;
                                unsigned lo = 0;
                                if (hex4(lo) && lo >= 0xDC00 && lo <= 0xDFFF) {
                                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                                } else { i = save; cp = 0xFFFD; }
                            } else cp = 0xFFFD;
                        } else if (cp >= 0xDC00 && cp <= 0xDFFF) {
                            cp = 0xFFFD;                              // lone low surrogate
                        }
                        appendUtf8(out, cp);
                        break;
                    }
                    default: return fail("invalid escape character");
                }
            } else {
                out.push_back(c);
                i++;
            }
        }
    }

    bool parseNumber(Ptr& out) {
        size_t start = i;
        if (i < s.size() && s[i] == '-') i++;
        while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
        if (i < s.size() && s[i] == '.') { i++; while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++; }
        if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
            i++;
            if (i < s.size() && (s[i] == '+' || s[i] == '-')) i++;
            while (i < s.size() && s[i] >= '0' && s[i] <= '9') i++;
        }
        if (i == start) return fail("invalid number");
        double d = 0;
        try { d = std::stod(s.substr(start, i - start)); } catch (...) { return fail("number out of range"); }
        out = number(d);
        return true;
    }
};

inline bool parse(const std::string& text, Ptr& out, std::string& err) {
    Parser p(text);
    bool ok = p.parseValue(out);
    err = p.err;
    if (!ok) out = nullptr;
    return ok;
}

} // namespace mj
