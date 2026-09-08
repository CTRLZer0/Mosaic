#include <crt_externs.h>
#include <stdlib.h>
#include <string.h>

static int capturedArgc;
static char capturedArgv0[256];
static char capturedToken[256];
static char capturedProgname[256];

static void copyValue(char* output, size_t capacity, const char* value) {
    if (capacity == 0) return;
    if (value == NULL) value = "";
    size_t length = strlen(value);
    if (length >= capacity) length = capacity - 1;
    memcpy(output, value, length);
    output[length] = '\0';
}

__attribute__((constructor))
static void captureDarwinProcessContext(void) {
    int* argc = _NSGetArgc();
    char*** argv = _NSGetArgv();
    capturedArgc = argc != NULL ? *argc : -1;
    copyValue(capturedArgv0, sizeof(capturedArgv0),
              argv != NULL && *argv != NULL ? (*argv)[0] : NULL);
    copyValue(capturedToken, sizeof(capturedToken),
              getenv("MOSAIC_CONSTRUCTOR_TOKEN"));
    copyValue(capturedProgname, sizeof(capturedProgname), getprogname());
}

int mosaic_fixture_constructor_argc(void) { return capturedArgc; }
const char* mosaic_fixture_constructor_argv0(void) { return capturedArgv0; }
const char* mosaic_fixture_constructor_token(void) { return capturedToken; }
const char* mosaic_fixture_constructor_progname(void) { return capturedProgname; }
