// Minimal C client. Input: .shc filename. Output: packed RGB8 or RGBA8 on stdout.
#include "shc.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <wchar.h>
#endif

#ifdef _WIN32
// x86: i686-w64-mingw32-clang -municode example.c shc.lib -o example.exe
// x64: x86_64-w64-mingw32-clang -municode example.c shc.lib -o example.exe
// MSVC (matching developer prompt): cl example.c shc.lib
int wmain(int argc, wchar_t **argv) {
    _setmode(_fileno(stdout),_O_BINARY);
    int rgba = argc == 3 && wcscmp(argv[2], L"--rgba") == 0;
    if (argc != 2 && !rgba) return 1;
    FILE *fp = _wfopen(argv[1], L"rb");
#else
int main(int argc, char **argv) {
    int rgba = argc == 3 && strcmp(argv[2], "--rgba") == 0;
    if (argc != 2 && !rgba) return 1;
    FILE *fp = fopen(argv[1], "rb");
#endif
    if (!fp) return 1;
    unsigned char *src = NULL, *rgb = NULL;
    int result = 1;
    if (fseek(fp, 0, SEEK_END) != 0) goto done;
    long n = ftell(fp);
    if (n < 29 || n > 512L * 1024 * 1024) goto done;
    rewind(fp);
    src = malloc((size_t)n);
    if (!src || fread(src, 1, (size_t)n, fp) != (size_t)n) goto done;
    unsigned w, h;
    int rc = shc_info(src, (size_t)n, &w, &h);
    if (rc) {
        fprintf(stderr, "shc_info: %d\n", rc);
        goto done;
    }
    size_t size = (size_t)w * h * (rgba ? 4 : 3);
    rgb = malloc(size);
    if (!rgb) goto done;
    rc = (rgba ? shc_decode_rgba : shc_decode)(src, (size_t)n, rgb, size, 8);
    if (rc) {
        fprintf(stderr, "shc_decode: %d\n", rc);
        goto done;
    }
    if (fwrite(rgb, 1, size, stdout) == size && fflush(stdout) == 0) result = 0;
done:
    free(rgb);
    free(src);
    fclose(fp);
    return result;
}
