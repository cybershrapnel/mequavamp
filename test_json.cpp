// test_json.cpp — headless tests for the minimal JSON parser/writer (src/json.h).
// Build: g++ -std=gnu++17 -O2 -Isrc test_json.cpp -o test_json.exe && ./test_json
#include "json.h"
#include <cstdio>
#include <string>

static int g_pass = 0, g_fail = 0;
static void check(bool cond, const char* name) {
    if (cond) { g_pass++; }
    else { g_fail++; printf("  FAIL: %s\n", name); }
}
static bool parseOk(const std::string& t, mj::Ptr& out) {
    std::string err;
    return mj::parse(t, out, err);
}

int main() {
    mj::Ptr v;

    // 1. simple object
    check(parseOk(R"({"cmd":"sort","by":"title"})", v) && v->isObj()
          && v->getS("cmd") == "sort" && v->getS("by") == "title", "simple object");

    // 2. array of numbers
    check(parseOk("[1,2,3]", v) && v->isArr() && v->arr.size() == 3
          && v->arr[0]->num == 1 && v->arr[2]->num == 3, "number array");

    // 3. nested structure
    {
        bool ok = parseOk(R"({"a":{"b":[1,"two",true,null]}})", v);
        const mj::Ptr* pa = ok ? v->find("a") : nullptr;
        ok = ok && pa && (*pa)->isObj();
        const mj::Ptr* pb = ok ? (*pa)->find("b") : nullptr;
        ok = ok && pb && (*pb)->isArr();
        if (ok) {
            const auto& a = (*pb)->arr;
            ok = a.size() == 4 && a[0]->num == 1 && a[1]->str == "two"
                 && a[2]->b == true && a[3]->isNull();
        }
        check(ok, "nested");
    }

    // 4. string escapes
    check(parseOk(R"("he said \"hi\"\n tab\there")", v)
          && v->str == "he said \"hi\"\n tab\there", "string escapes");
    check(parseOk(R"("back\\slash")", v) && v->str == "back\\slash", "backslash escape");
    check(parseOk(R"("slash\/here")", v) && v->str == "slash/here", "solidus escape");

    // 5. \u escapes -> UTF-8
    check(parseOk(R"("é")", v) && v->str == "\xC3\xA9", "u-escape é (2-byte)");
    // U+1F600 GRINNING FACE = surrogate pair D83D DE00 -> UTF-8 F0 9F 98 80
    check(parseOk(R"("\ud83d\ude00")", v) && v->str == "\xF0\x9F\x98\x80", "surrogate pair emoji");
    // lone high surrogate -> replacement char U+FFFD = EF BF BD
    check(parseOk(R"("\ud83d")", v) && v->str == "\xEF\xBF\xBD", "lone surrogate -> replacement");

    // 6. numbers
    check(parseOk("42", v) && v->num == 42, "int");
    check(parseOk("-3.5", v) && v->num == -3.5, "negative float");
    check(parseOk("1e3", v) && v->num == 1000, "exponent");
    check(parseOk("2.5e-2", v) && v->num == 0.025, "negative exponent");
    check(parseOk("0", v) && v->num == 0, "zero");

    // 7. literals
    check(parseOk("true", v) && v->b == true, "true");
    check(parseOk("false", v) && v->b == false, "false");
    check(parseOk("null", v) && v->isNull(), "null");

    // 8. empty containers + whitespace
    check(parseOk("{} ", v) && v->isObj() && v->obj.empty(), "empty object");
    check(parseOk("  [  ]  ", v) && v->isArr() && v->arr.empty(), "empty array w/ whitespace");
    check(parseOk(" {\n\t\"k\" :\t1\n} ", v) && v->getN("k") == 1, "whitespace/newlines");

    // 9. error handling (must return false, set err, not crash)
    { mj::Ptr bad; std::string err;
      bool ok1 = mj::parse("{invalid}", bad, err);
      bool ok2 = mj::parse("{\"a\":}", bad, err);
      bool ok3 = mj::parse("[1,2", bad, err);
      bool ok4 = mj::parse("\"unterminated", bad, err);
      bool ok5 = mj::parse("", bad, err);
      check(!ok1 && !ok2 && !ok3 && !ok4 && !ok5, "malformed inputs rejected");
      check(!err.empty(), "error message set on failure");
    }
    { mj::Ptr bad; std::string err;   // trailing content after a complete value is tolerated
      check(mj::parse("{\"a\":1} trailing", bad, err) && bad->getN("a") == 1, "trailing tolerated");
    }

    // 10. builder + dump + round-trip
    {
        auto root = mj::obj();
        root->set("cmd", mj::string("fixtag"));
        root->set("index", mj::number(3));
        root->set("title", mj::string("Bohemian \"Rhapsody\"\nQueen"));
        auto tags = mj::arr(); tags->push(mj::string("a")); tags->push(mj::string("b"));
        root->set("tags", tags);
        root->set("ok", mj::boolean(true));
        std::string json = mj::dump(root);
        mj::Ptr back; std::string err;
        bool ok = mj::parse(json, back, err);
        check(ok && back->isObj()
              && back->getS("cmd") == "fixtag"
              && back->getN("index") == 3
              && back->getS("title") == "Bohemian \"Rhapsody\"\nQueen"
              && (*back->find("tags"))->isArr() && (*back->find("tags"))->arr.size() == 2
              && (*back->find("tags"))->arr[1]->str == "b"
              && back->getB("ok") == true, "builder round-trip");
    }

    // 11. dump formatting (compact + indent)
    {
        auto o = mj::obj(); o->set("a", mj::number(1)); o->set("b", mj::string("x"));
        check(mj::dump(o) == R"({"a":1,"b":"x"})", "compact dump");
        std::string ind = mj::dump(o, 2);
        check(ind.find('\n') != std::string::npos && ind.find("  ") != std::string::npos, "indented dump has newlines");
    }

    // 12. integer-vs-float dump
    {
        check(mj::dump(mj::number(7)) == "7", "integer dump no decimal");
        check(mj::dump(mj::number(7.5)) == "7.5", "float dump");
    }

    // 13. deeply nested (stress recursion a bit)
    {
        std::string deep; for (int i = 0; i < 50; i++) deep += "[";
        deep += "1"; for (int i = 0; i < 50; i++) deep += "]";
        check(parseOk(deep, v) && v->isArr(), "deep nesting parse");
        mj::Ptr cur = v; int depth = 0;
        while (cur && cur->isArr() && !cur->arr.empty()) { cur = cur->arr[0]; depth++; }
        check(depth == 50 && cur && cur->num == 1, "deep nesting navigate");
    }

    // 14. object key ordering preserved
    {
        check(parseOk(R"({"z":1,"a":2,"m":3})", v)
              && v->obj.size() == 3 && v->obj[0].first == "z" && v->obj[1].first == "a" && v->obj[2].first == "m",
              "key order preserved");
    }

    // 15. duplicate keys: last wins
    check(parseOk(R"({"a":1,"a":2})", v) && v->getN("a") == 2 && v->obj.size() == 1, "duplicate key last-wins");

    printf("\nJSON tests: %d passed, %d failed\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
