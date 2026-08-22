#include <stdio.h>

static const char message[] = "Legacy dyld fixups executed inside Mosaic";
static const char* selected_message = message;

extern int mosaic_legacy_answer(void);

int main(void) {
    if (mosaic_legacy_answer() != 42) {
        return 2;
    }
    puts(selected_message);
    return selected_message == message ? 0 : 1;
}
