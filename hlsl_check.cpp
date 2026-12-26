// Standalone HLSL compile check: extracts the shader strings from dropviz.cpp
// the same way the app does (via #include of a generated header is overkill —
// instead we re-declare the sources by pulling them from dropviz.cpp text).
// Simpler: this file is compiled together with a tiny shim that includes the
// R"HL(...)HL" literals by re-running the same extraction. To avoid duplicating
// 900 lines, we #define the extraction at compile time: just include the
// dropviz.cpp constants section... which we can't (it has D3D includes).
// => Instead: read dropviz.cpp at runtime, extract the R"HL(...)HL" blocks,
//    compile each with D3DCompile, print every error.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>
#include <fstream>
#include <sstream>

static std::string readFile(const char* path) {
    std::ifstream f(path, std::ios::binary);
    std::stringstream ss;
    ss << f.rdbuf();
    return ss.str();
}

// extract: const char* NAME = R"HL( ... )HL"
static std::vector<std::pair<std::string, std::string>> extractHL(const std::string& src) {
    std::vector<std::pair<std::string, std::string>> out;
    size_t pos = 0;
    while ((pos = src.find("R\"HL(", pos)) != std::string::npos) {
        size_t nameStart = src.rfind("const char*", pos);
        std::string name = "?";
        if (nameStart != std::string::npos && pos - nameStart < 64) {
            size_t p = nameStart + 12;
            std::string n;
            while (p < pos && (isalnum((unsigned char)src[p]) || src[p] == '_')) n += src[p++];
            name = n;
        }
        size_t bodyStart = pos + 6;
        size_t bodyEnd = src.find(")HL\"", bodyStart);
        if (bodyEnd == std::string::npos) break;
        out.push_back({ name, src.substr(bodyStart, bodyEnd - bodyStart) });
        pos = bodyEnd + 5;
    }
    return out;
}

static bool compileOne(const std::string& name, const std::string& src, const char* target, const char* entry) {
    ID3DBlob* blob = nullptr;
    ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(src.c_str(), src.size(), name.c_str(), nullptr, nullptr,
                            entry, target, 0, 0, &blob, &err);
    if (FAILED(hr)) {
        printf("FAIL %s [%s/%s]:\n%s\n", name.c_str(), target, entry,
               err ? (char*)err->GetBufferPointer() : "(no blob)");
        if (err) err->Release();
        if (blob) blob->Release();
        return false;
    }
    printf("ok   %s [%s/%s]\n", name.c_str(), target, entry);
    if (blob) blob->Release();
    return true;
}

int main(int argc, char** argv) {
    const char* path = argc > 1 ? argv[1] : "src/dropviz.cpp";
    std::string src = readFile(path);
    if (src.empty()) { printf("cannot read %s\n", path); return 2; }
    auto blocks = extractHL(src);
    printf("extracted %zu HL blocks\n", blocks.size());

    // find prelude + bodies + tail
    std::string prelude, osdTail;
    std::vector<std::string> bodies;
    std::string vs, blit;
    for (auto& kv : blocks) {
        if (kv.first == "kPrelude") prelude = kv.second;
        else if (kv.first == "kOsdTail") osdTail = kv.second;
        else if (kv.first == "kVS") vs = kv.second;
        else if (kv.first.rfind("kBody", 0) == 0) bodies.push_back(kv.second);
    }
    // makeBlitPS source: the blit shader literal (psBlit) — find by content
    for (auto& kv : blocks) {
        if (kv.second.find("uPrev.Sample") != std::string::npos && kv.first != "kPrelude")
            blit = kv.second;
    }
    printf("prelude=%zu bodies=%zu osdTail=%zu vs=%zu blit=%zu\n",
           prelude.size(), bodies.size(), osdTail.size(), vs.size(), blit.size());
    if (!compileOne("kVS", vs, "vs_5_0", "main")) return 1;

    int fails = 0;
    for (size_t i = 0; i < bodies.size(); i++) {
        std::string combined = prelude + "\n"
            "float4 mainPS(float4 pos : SV_Position) : SV_Target {\n"
            "    float2 frag = pos.xy;\n"
            "    float2 p = P(frag);\n"
            "    float3 col = float3(0.0, 0.0, 0.0);\n"
            + bodies[i] + "\n" + osdTail;
        char nm[32];
        snprintf(nm, sizeof(nm), "kBody%zu", i);
        if (!compileOne(nm, combined, "ps_5_0", "mainPS")) fails++;
    }
    if (!blit.empty()) {
        if (!compileOne("blit", blit, "ps_5_0", "mainPS")) fails++;
    }
    printf("=== %d shader failures ===\n", fails);
    return fails ? 1 : 0;
}
