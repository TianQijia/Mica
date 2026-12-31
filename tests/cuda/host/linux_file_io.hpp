// Test-only Linux shim for the production macOS exclusive rename API.
// Not linked into Mica and not a general macOS implementation.
#pragma once
#include <fcntl.h>
#include <sys/syscall.h>
#include <unistd.h>
#define RENAME_EXCL 1
inline int renamex_np(const char* a, const char* b, unsigned int) {
    return int(syscall(SYS_renameat2, AT_FDCWD, a, AT_FDCWD, b, RENAME_EXCL));
}
