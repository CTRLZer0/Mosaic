#include <stdio.h>

static const char message[] = "Legacy dyld fixups executed inside Mosaic";
static const char* selected_message = message;

int main(void) {
    puts(selected_message);
    return selected_message == message ? 0 : 1;
}
