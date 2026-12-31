#include <windows.h>
#include <cstdio>
int wmain(int argc, wchar_t** argv) {
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOOPENFILEERRORBOX);
    if (argc != 3 || !LoadLibraryW(argv[1])) return 2;
    auto dll = LoadLibraryExW(argv[2], nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    auto error = dll ? 0 : GetLastError();
    std::printf("Steam client load error = %lu\n", error);
    return dll ? 0 : 1;
}
