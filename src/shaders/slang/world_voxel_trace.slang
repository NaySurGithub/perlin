#pragma once

// Original bounded, world-space voxel traversal. The 64^3 RGBA8 grid uses
// integer pixel loads and an appended block material table, no screen depth, hardware RT, or storage-image support.
// Alpha: 0 = empty, 16 = verified empty brick, 32 = transmissive water, 127 = unknown,
// 160/192 = lower/upper half slab, 208 = stair, 224 = foliage, 255 = solid.
struct SoftwareRayHit {
    vec3 localPosition;
    vec3 normal;
    float material;
    float emission;
    float distance;
};

bool rayCellInside(int3 cell)
{
    return all(cell >= int3(0, 0, 0)) && all(cell < int3(64, 64, 64));
}

float rayBudget()
{
    return u_packEffects.w < 0.5 ? 16.0 : (u_packEffects.w < 1.5 ? 32.0 : 48.0);
}

// Level-zero alpha test for the cutout cube actually intersected by the ray.
bool rayLeaf(vec3 point, vec3 face, int material)
{
    vec3 p = fract(point - face * 0.001);
    int at = 262144 + 3 * material + (face.y < -0.5 ? 1 : 0);
    vec4 tiles = texelFetch(s_colortex15, int2(at % 512, at / 512), 0);
    vec2 pair = abs(face.y) > 0.5 ? tiles.rg : tiles.ba;
    float tile = floor(pair.x * 255.0 + 0.5) + 256.0 * floor(pair.y * 255.0 + 0.5);
    vec2 uv = abs(face.y) > 0.5 ? p.xz :
        (abs(face.x) > 0.5 ? vec2(p.z, 1.0-p.y) : vec2(p.x, 1.0-p.y));
    return perlinAtlasLod(vec3(uv,tile),0.0).a >= 0.5;
}

// A stair has at most three interior plane crossings. Midpoint classification
// handles rays parallel to a half plane and ties without advancing by an epsilon.
bool rayStair(vec3 p, vec3 direction, int3 cell, int material, float leave,
              inout float enter, inout vec3 face)
{
    int at = 262144 + 3 * material + 2;
    int mask = int(floor(texelFetch(s_colortex15,int2(at % 512,at / 512),0).b * 255.0 + 0.5));
    vec3 center = vec3(cell) + vec3_splat(0.5);
    vec3 sep = center - p;
    vec3 t = vec3(abs(direction.x) < 1e-7 ? 1e8 : sep.x / direction.x,
                  abs(direction.y) < 1e-7 ? 1e8 : sep.y / direction.y,
                  abs(direction.z) < 1e-7 ? 1e8 : sep.z / direction.z);
    [loop] for (int segment = 0; segment < 4; ++segment) {
        float end = leave;
        if (t.x > enter) end = min(end,t.x);
        if (t.y > enter) end = min(end,t.y);
        if (t.z > enter) end = min(end,t.z);
        vec3 mid = p + direction * (0.5 * (enter+end));
        int bit = (mid.x >= center.x ? 1 : 0) + (mid.z >= center.z ? 2 : 0) + (mid.y >= center.y ? 4 : 0);
        if ((mask & (1 << bit)) != 0) return true;
        if (end >= leave) break;
        face = end == t.x ? vec3(-sign(direction.x),0.0,0.0) :
               end == t.y ? vec3(0.0,-sign(direction.y),0.0) : vec3(0.0,0.0,-sign(direction.z));
        enter = end;
    }
    return false;
}

// Returns 1 for a hit, 0 for a verified clear segment, -1 for unavailable
// geometry. Out-of-volume and unstreamed terrain are never assumed empty.
int traceSoftwareRay(vec3 relative, vec3 direction, float limit, out SoftwareRayHit hit)
{
    hit.localPosition = vec3_splat(0.0);
    hit.normal = vec3_splat(0.0);
    hit.material = 0.0;
    hit.emission = 0.0;
    hit.distance = limit;
    if (u_rayGrid.w < 0.5 || dot(direction, direction) < 0.5)
        return -1;
    vec3 p = relative - u_rayGrid.xyz;
    if (any(p < vec3_splat(0.0)) || any(p >= vec3_splat(64.0)))
        return -1;
    int3 cell = int3(floor(p));
    int3 advance = int3(direction.x < 0.0 ? -1 : 1,
                        direction.y < 0.0 ? -1 : 1,
                        direction.z < 0.0 ? -1 : 1);
    vec3 delta = 1.0 / max(abs(direction), vec3_splat(1.0e-7));
    vec3 boundary = vec3(cell) + vec3(advance.x > 0 ? 1.0 : 0.0,
                                     advance.y > 0 ? 1.0 : 0.0,
                                     advance.z > 0 ? 1.0 : 0.0);
    vec3 nextT = abs(boundary - p) * delta;
    if (abs(direction.x) < 1.0e-7) nextT.x = 1.0e8;
    if (abs(direction.y) < 1.0e-7) nextT.y = 1.0e8;
    if (abs(direction.z) < 1.0e-7) nextT.z = 1.0e8;
    float t = 0.0;
    vec3 normal = -direction;
    [loop] for (int i = 0; i < 96; ++i) {
        if (!rayCellInside(cell)) return -1;
        // At an edge/corner, skip cells touched only at zero-length segments.
        float endT = min(nextT.x, min(nextT.y, nextT.z));
        if (endT > t && t < limit) {
            int index = cell.x + 64 * (cell.z + 64 * cell.y);
            vec4 encoded = texelFetch(s_colortex15, int2(index % 512, index / 512), 0);
            int kind = int(floor(encoded.a * 255.0 + 0.5));
            [branch] if (kind == 16) {
                // Jump directly to the first exit face of a verified 4^3 air brick.
                // Count each crossed plane instead of rounding the new world position.
                int3 local = cell % 4;
                int3 more = int3(advance.x > 0 ? 3-local.x : local.x,
                                 advance.y > 0 ? 3-local.y : local.y,
                                 advance.z > 0 ? 3-local.z : local.z);
                vec3 exits = nextT + vec3(more) * delta;
                float jump = min(exits.x,min(exits.y,exits.z));
                if (jump >= limit) return 0;
                int3 steps = int3(nextT <= vec3_splat(jump)) +
                             int3(nextT + delta <= vec3_splat(jump)) +
                             int3(nextT + 2.0*delta <= vec3_splat(jump)) +
                             int3(nextT + 3.0*delta <= vec3_splat(jump));
                normal = jump == exits.z ? vec3(0.0,0.0,-float(advance.z)) :
                         jump == exits.y ? vec3(0.0,-float(advance.y),0.0) : vec3(-float(advance.x),0.0,0.0);
                cell += steps * advance;
                nextT += vec3(steps) * delta;
                t = jump;
                continue;
            }
            if (kind == 127) return -1;
            [branch] if (kind >= 160) {
                float enter = t;
                float leave = min(endT, limit);
                vec3 face = normal;
                int material = int(floor(encoded.r * 255.0 + 0.5)) + 256 * int(floor(encoded.g * 255.0 + 0.5));
                if (kind == 224) {
                    if (enter <= 0.0) return -1;
                    if (!rayLeaf(p + direction * enter,face,material)) leave = enter;
                } else if (kind == 208) {
                    if (!rayStair(p,direction,cell,material,leave,enter,face)) leave = enter;
                } else if (kind != 255) {
                    float lo = float(cell.y) + (kind == 192 ? 0.5 : 0.0);
                    float hi = lo + 0.5;
                    if (abs(direction.y) < 1.0e-7) {
                        if (p.y < lo || p.y >= hi) leave = enter;
                    } else {
                        float a = (lo - p.y) / direction.y;
                        float b = (hi - p.y) / direction.y;
                        float slabEnter = min(a,b);
                        if (slabEnter > enter) {
                            enter = slabEnter;
                            face = vec3(0.0, direction.y > 0.0 ? -1.0 : 1.0, 0.0);
                        }
                        leave = min(leave, max(a,b));
                    }
                }
                if (leave > enter) {
                    if (enter <= 0.0) return -1;
                    hit.localPosition = p + direction * enter;
                    hit.normal = face;
                    hit.material = float(material);
                    hit.distance = enter;
                    hit.emission = floor(encoded.b * 255.0 + 0.5) / 15.0;
                    return 1;
                }
            }
        }
        if (endT >= limit) return 0;
        // Stable tie handling: zero-length intervals are ignored on the next
        // iteration, so an edge contact cannot create a false shadow.
        if (nextT.x <= nextT.y && nextT.x <= nextT.z) {
            cell.x += advance.x;
            normal = vec3(-float(advance.x), 0.0, 0.0);
            nextT.x += delta.x;
        } else if (nextT.y <= nextT.z) {
            cell.y += advance.y;
            normal = vec3(0.0, -float(advance.y), 0.0);
            nextT.y += delta.y;
        } else {
            cell.z += advance.z;
            normal = vec3(0.0, 0.0, -float(advance.z));
            nextT.z += delta.z;
        }
        t = endT;
    }
    return -1;
}

