#pragma once

#include <errno.h>
#include <stdio.h>
#include <unistd.h>
#include <string>

namespace nbt {

const char kAaCallState[] = "/fs/ram3/nbt-aa-native/call.state";

inline void clearAaCallState(const char* path) {
    if (unlink(path) != 0 && errno != ENOENT) perror("AA clear call state");
}

inline void writeAaCallState(const char* path, bool active) {
    const std::string temp = std::string(path) + ".tmp";
    FILE* f = fopen(temp.c_str(), "w");
    if (!f) { perror("AA open call state"); return; }
    const bool written = fputs(active ? "1\n" : "0\n", f) >= 0;
    if (!written) perror("AA write call state");
    const bool closed = fclose(f) == 0;
    if (!closed) perror("AA close call state");
    if (written && closed) {
        if (rename(temp.c_str(), path) == 0) return;
        perror("AA publish call state");
    }
    clearAaCallState(temp.c_str());
}

inline bool aaCallBlocksSkip(const char* path) {
    FILE* f = fopen(path, "r");
    if (!f) {
        if (errno == ENOENT) return false;
        perror("AA read call state");
        return true;
    }
    const int value = fgetc(f);
    const int newline = fgetc(f);
    const int end = fgetc(f);
    const bool valid = !ferror(f) && (value == '0' || value == '1') && newline == '\n' && end == EOF;
    fclose(f);
    if (!valid) fprintf(stderr, "AA invalid call state: %s\n", path);
    return !valid || value == '1';
}

} // namespace nbt
