#pragma once

#include <stdbool.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum MOSAICGuestProcessContextResult {
    MOSAICGuestProcessContextOK = 0,
    MOSAICGuestProcessContextInvalidArgument = 1,
    MOSAICGuestProcessContextFoundationUnavailable = 2,
    MOSAICGuestProcessContextInvalidBundle = 3,
    MOSAICGuestProcessContextInvalidUTF8 = 4,
} MOSAICGuestProcessContextResult;

MOSAICGuestProcessContextResult MOSAICGuestProcessContextSetBundlePath(const char* bundlePath);
MOSAICGuestProcessContextResult MOSAICGuestProcessContextSetArguments(
    int argc, const char* const* argv);
void MOSAICGuestProcessContextReset(void);
bool MOSAICGuestProcessContextIsInstalled(void);

#ifdef __cplusplus
}
#endif
