// compile one HLSL file: hlsl_variant.exe file src target entry
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3dcompiler.h>
#include <cstdio>
#include <string>
#include <fstream>
#include <sstream>

int main(int argc, char** argv) {
    if (argc < 5) { printf("usage: file src target entry\n"); return 2; }
    std::ifstream f(argv[1], std::ios::binary);
    std::stringstream ss; ss << f.rdbuf();
    std::string src = ss.str();
    ID3DBlob* blob = nullptr; ID3DBlob* err = nullptr;
    HRESULT hr = D3DCompile(src.c_str(), src.size(), argv[1], nullptr, nullptr,
                            argv[4], argv[3], 0, 0, &blob, &err);
    if (FAILED(hr)) {
        printf("FAIL:\n%s\n", err ? (char*)err->GetBufferPointer() : "(none)");
        if (err) err->Release();
        if (blob) blob->Release();
        return 1;
    }
    printf("ok\n");
    if (blob) blob->Release();
    return 0;
}
