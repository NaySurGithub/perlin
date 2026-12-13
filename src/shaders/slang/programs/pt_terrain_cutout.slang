// conduit:optional-program
#include "pt_terrain.slang"
[shader("vertex")]
PtVarying vsMain(PtVertex v) { return ptVertex(v); }
[shader("fragment")]
float4 fsMain(PtVarying v) : SV_Target { return ptTerrain(v,1); }
