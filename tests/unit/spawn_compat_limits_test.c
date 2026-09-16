#include <assert.h>
#include <errno.h>
#include <stdlib.h>
#include <string.h>

#include "src/compatibility/shims/ios/system/MosaicSpawnCompat.c"

const struct MosaicCommandBrokerV1* mosaic_command_broker_current(void) {
    return NULL;
}

int main(void) {
    size_t budget = MOSAIC_COMMAND_MAX_TEXT_BYTES;
    char* valid[] = {"tool", "argument", NULL};
    int count = 0;
    char** copy = mosaicCopyVector(valid, &budget, &count);
    assert(copy != NULL && count == 2);
    assert(strcmp(copy[0], "tool") == 0 && strcmp(copy[1], "argument") == 0);
    mosaicFreeVector(copy);

    char* oversized = malloc(MOSAIC_COMMAND_MAX_ENTRY_BYTES + 2u);
    assert(oversized != NULL);
    memset(oversized, 'x', MOSAIC_COMMAND_MAX_ENTRY_BYTES + 1u);
    oversized[MOSAIC_COMMAND_MAX_ENTRY_BYTES + 1u] = '\0';
    char* oversizedVector[] = {oversized, NULL};
    budget = MOSAIC_COMMAND_MAX_TEXT_BYTES;
    errno = 0;
    assert(mosaicCopyVector(oversizedVector, &budget, NULL) == NULL);
    assert(errno == E2BIG);
    free(oversized);

    char** saturated = calloc(MOSAIC_COMMAND_MAX_VECTOR_ENTRIES, sizeof(char*));
    assert(saturated != NULL);
    for (size_t index = 0; index < MOSAIC_COMMAND_MAX_VECTOR_ENTRIES; ++index)
        saturated[index] = "x";
    budget = MOSAIC_COMMAND_MAX_TEXT_BYTES;
    errno = 0;
    assert(mosaicCopyVector(saturated, &budget, NULL) == NULL);
    assert(errno == E2BIG);
    free(saturated);

    char* longPath = malloc(MOSAIC_COMMAND_MAX_CWD_BYTES + 2u);
    assert(longPath != NULL);
    memset(longPath, 'p', MOSAIC_COMMAND_MAX_CWD_BYTES + 1u);
    longPath[MOSAIC_COMMAND_MAX_CWD_BYTES + 1u] = '\0';
    errno = 0;
    assert(mosaicDuplicateBoundedString(longPath, MOSAIC_COMMAND_MAX_CWD_BYTES, NULL) == NULL);
    assert(errno == E2BIG);
    free(longPath);

    size_t tinyBudget = 3;
    errno = 0;
    char* budgetCopy =
        mosaicDuplicateBoundedString("four", MOSAIC_COMMAND_MAX_ENTRY_BYTES, &tinyBudget);
    assert(budgetCopy == NULL && errno == E2BIG);

    puts("spawn compatibility input limit contracts passed");
    return 0;
}
