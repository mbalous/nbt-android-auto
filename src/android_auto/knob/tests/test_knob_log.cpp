#include "../knob_log.hpp"
#include <assert.h>

int main() {
    FILE* out = tmpfile();
    assert(out);
    bool newLine = true;
    knobLogLines(out, "first", 12034, newLine);
    knobLogLines(out, " continued\nsecond\n", 12100, newLine);
    knobLogLines(out, "no clock\n", -1, newLine);
    rewind(out);
    char text[100] = {};
    const size_t n = fread(text, 1, sizeof(text) - 1, out);
    assert(n && strcmp(text, "12.034 first continued\n12.100 second\nno clock\n") == 0);
    fclose(out);
}
