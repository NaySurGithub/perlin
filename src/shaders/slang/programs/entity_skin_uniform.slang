#define PERLIN_SKIN_UNIFORM 1
#include "entity_skin_shared.slang"

[numthreads(64, 1, 1)]
void csMain(uint3 id : SV_DispatchThreadID)
{
    skinVertex(id.x);
}
