#include "engine/installation.hpp"
#include <cerrno>
#include <cstdio>
#include <cstring>
#include <exception>
#include <unistd.h>
#include <vector>

// Use the editor's CLI entry point, preserving every argument and inherited
// stream. execv keeps the same pid, exit status and signal behavior.
int main(int argc, char** argv) {
    try {
        auto editor = (meridian::installationDirectory() / "Meridian").string();
        char flag[] = "--cli";
        std::vector<char*> args{editor.data(), flag};
        args.insert(args.end(), argv + 1, argv + argc);
        args.push_back(nullptr);
        ::execv(editor.c_str(), args.data());
        std::fprintf(stderr, "Cannot start Meridian: %s\n", std::strerror(errno));
    } catch (const std::exception& error) {
        std::fprintf(stderr, "Cannot start Meridian: %s\n", error.what());
    }
    return 127;
}
