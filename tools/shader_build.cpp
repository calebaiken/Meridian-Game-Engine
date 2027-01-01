#include <d3dcompiler.h>
#include <wrl/client.h>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <span>
#include <stdexcept>
#include <string_view>

namespace {
using Microsoft::WRL::ComPtr;
namespace fs = std::filesystem;

struct Entry {
    const char* name;
    const char* profile;
};
constexpr Entry studio[] = {{"studioVS", "vs_4_0"}, {"studioPS", "ps_4_0"}};
constexpr Entry entries[] = {
    {"meshVS", "vs_5_0"},        {"shadowVS", "vs_5_0"},       {"fullscreenVS", "vs_5_0"},
    {"surfacePS", "ps_5_0"},     {"shadowPS", "ps_5_0"},       {"backdropPS", "ps_5_0"},
    {"finishPS", "ps_5_0"},      {"bloomExtractPS", "ps_5_0"}, {"bloomReducePS", "ps_5_0"},
    {"bloomExpandPS", "ps_5_0"}, {"accumulatePS", "ps_5_0"},   {"contactPS", "ps_5_0"},
};

void check(HRESULT result, const char* operation, Entry entry) {
    if (FAILED(result)) {
        char message[160];
        std::snprintf(message, sizeof(message), "%s %s (%s) failed with HRESULT 0x%08X", operation,
                      entry.name, entry.profile, unsigned(result));
        throw std::runtime_error(message);
    }
}

ComPtr<ID3DBlob> compile(const wchar_t* source, Entry entry, bool debug) {
    const UINT flags = D3DCOMPILE_ENABLE_STRICTNESS | (debug ? D3DCOMPILE_DEBUG | D3DCOMPILE_SKIP_OPTIMIZATION
                                                             : D3DCOMPILE_OPTIMIZATION_LEVEL3);
    ComPtr<ID3DBlob> code, diagnostics;
    const auto result = D3DCompileFromFile(source, nullptr, D3D_COMPILE_STANDARD_FILE_INCLUDE, entry.name,
                                           entry.profile, flags, 0, &code, &diagnostics);
    if (diagnostics) {
        const auto text = static_cast<const char*>(diagnostics->GetBufferPointer());
        auto length = diagnostics->GetBufferSize();
        if (length && !text[length - 1])
            --length;
        std::fwrite(text, 1, length, stderr);
        if (length && text[length - 1] != '\n')
            std::fputc('\n', stderr);
    }
    check(result, "Compile", entry);
    if (debug)
        return code;

    // Keep the input/output signatures. CreateInputLayout consumes meshVS directly.
    constexpr UINT strip = D3DCOMPILER_STRIP_REFLECTION_DATA | D3DCOMPILER_STRIP_DEBUG_INFO |
                           D3DCOMPILER_STRIP_TEST_BLOBS | D3DCOMPILER_STRIP_PRIVATE_DATA;
    ComPtr<ID3DBlob> compact;
    check(D3DStripShader(code->GetBufferPointer(), code->GetBufferSize(), strip, &compact), "Strip", entry);
    if (std::string_view(entry.name) == "meshVS") {
        ComPtr<ID3DBlob> signature;
        check(D3DGetInputSignatureBlob(compact->GetBufferPointer(), compact->GetBufferSize(), &signature),
              "Read input signature", entry);
    }
    return compact;
}

void emit(std::ostream& stream, Entry entry, ID3DBlob& code) {
    const auto bytes = static_cast<const unsigned char*>(code.GetBufferPointer());
    const auto size = code.GetBufferSize();
    stream << "alignas(4) inline constexpr unsigned char " << entry.name << "[] = {";
    for (size_t i = 0; i < size; ++i) {
        if (i % 24 == 0)
            stream << "\n    ";
        stream << unsigned(bytes[i]) << ',';
    }
    stream << "\n};\n";
}
} // namespace

int wmain(int argc, wchar_t** argv) {
    const std::wstring_view mode = argc == 4 ? argv[3] : L"";
    if (mode != L"debug" && mode != L"release") {
        std::fputs("Usage: meridian-shader-build source.hlsl output.hpp debug|release\n", stderr);
        return 2;
    }
    const fs::path header(argv[2]);
    auto staging = header;
    staging += L".tmp";
    try {
        std::ofstream stream;
        stream.exceptions(std::ios::badbit | std::ios::failbit);
        stream.open(staging, std::ios::binary);
        stream << "#pragma once\nnamespace meridian::shaders {\n";
        size_t total = 0;
        const std::span<const Entry> program = fs::path(argv[1]).filename() == L"studio.hlsl"
                                                   ? std::span<const Entry>(studio)
                                                   : std::span<const Entry>(entries);
        for (auto entry : program) {
            auto code = compile(argv[1], entry, mode == L"debug");
            total += code->GetBufferSize();
            emit(stream, entry, *code.Get());
        }
        stream << "} // namespace meridian::shaders\n";
        stream.close();
        fs::rename(staging, header);
        std::printf("Meridian shader bytecode: %zu bytes\n", total);
        return 0;
    } catch (const std::exception& error) {
        std::error_code ignored;
        fs::remove(staging, ignored);
        std::fprintf(stderr, "Shader build failed: %s\n", error.what());
        return 1;
    }
}
