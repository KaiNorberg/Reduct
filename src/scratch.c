#include <reduct/scratch.h>

#include <string.h>

REDUCT_API void reduct_scratch_local_init(reduct_scratch_local_t* local)
{
    assert(local != NULL);

    memset(local, 0, sizeof(reduct_scratch_local_t));
}

REDUCT_API void reduct_scratch_local_deinit(reduct_scratch_local_t* local)
{
    assert(local != NULL);

    for (size_t i = 0; i < local->capacity; i++)
    {
        free(local->buffers[i].buffer);
        local->buffers[i].buffer = NULL;
        local->buffers[i].length = 0;
    }

    free(local->buffers);

    local->buffers = NULL;
    local->capacity = 0;
    local->size = 0;
}
