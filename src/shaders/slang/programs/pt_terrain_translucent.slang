// conduit:optional-program
#include "pt_water.slang"
[shader("vertex")]
PtVarying vsMain(PtVertex v) { return ptVertex(v); }
[shader("fragment")]
float4 fsMain(PtVarying v) : SV_Target { return ptWater(v); }
