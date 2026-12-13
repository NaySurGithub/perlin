#pragma once

// Original bounded, world-space voxel traversal. The 64^3 RGBA8 grid uses
// integer pixel loads and an appended block material table, no screen depth, hardware RT, or storage-image support.
// Alpha: 0 = empty, 16 = verified empty brick, 32 = transmissive water, 127 = unknown,
// 160/192 = lower/upper half slab, 255 = opaque full block.
struct SoftwareRayHit {
    vec3 localPosition;
    vec3 normal;
    float material;
    float emission;
};

bool rayCellInside(int3 cell)
{
    return all(cell >= int3(0, 0, 0)) && all(cell < int3(64, 64, 64));
}

float rayBudget()
{
    return u_packEffects.w < 0.5 ? 16.0 : (u_packEffects.w < 1.5 ? 32.0 : 48.0);
}

// Returns 1 for a hit, 0 for a verified clear segment, -1 for unavailable
// geometry. Out-of-volume and unstreamed terrain are never assumed empty.
int traceSoftwareRay(vec3 relative, vec3 direction, float limit, out SoftwareRayHit hit)
{
    hit.localPosition = vec3_splat(0.0);
    hit.normal = vec3_splat(0.0);
    hit.material = 0.0;
    hit.emission = 0.0;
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
    int3 clearBrick = int3(-1, -1, -1);
    [loop] for (int i = 0; i < 96; ++i) {
        if (!rayCellInside(cell)) return -1;
        // At an edge/corner, skip cells touched only at zero-length segments.
        float endT = min(nextT.x, min(nextT.y, nextT.z));
        if (endT > t && t < limit) {
            int3 brick = cell / 4;
            // Only a completely known-empty brick may suppress lookups.
            // Keep the same fine DDA arithmetic at brick boundaries, including
            // grazing ties, instead of advancing by an arbitrary epsilon.
            if (any(brick != clearBrick)) {
                int index = cell.x + 64 * (cell.z + 64 * cell.y);
                vec4 encoded = texelFetch(s_colortex15, int2(index % 512, index / 512), 0);
                int kind = int(floor(encoded.a * 255.0 + 0.5));
                if (kind == 16) clearBrick = brick;
                if (kind == 127) return -1;
                if (kind == 255 || kind == 160 || kind == 192) {
                    float enter = t;
                    float leave = min(endT, limit);
                    vec3 face = normal;
                    if (kind != 255) {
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
                        hit.material = floor(encoded.r * 255.0 + 0.5) + 256.0 * floor(encoded.g * 255.0 + 0.5);
                        hit.emission = floor(encoded.b * 255.0 + 0.5) / 15.0;
                        return 1;
                    }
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

