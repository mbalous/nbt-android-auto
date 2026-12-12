#ifndef NBT_KNOB_LOG_HPP
#define NBT_KNOB_LOG_HPP

#include <stdio.h>
#include <string.h>

inline void knobLogLines(FILE* out, const char* text, long long ms, bool& newLine) {
    while (*text) {
        if (newLine && ms >= 0) fprintf(out, "%lld.%03d ", ms / 1000, (int)(ms % 1000));
        const char* newline = strchr(text, '\n');
        const size_t length = newline ? (size_t)(newline + 1 - text) : strlen(text);
        fwrite(text, 1, length, out);
        newLine = newline != NULL;
        text += length;
    }
}

#endif
