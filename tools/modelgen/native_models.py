"""Bedrock-specific meshes for block models that differ from the Java assets."""

TEXTURES = {
    "native/bell_stone": "textures/blocks/stone",
    "native/bell_wood": "textures/blocks/planks_big_oak",
    "native/heavy_core": "textures/blocks/heavy_core",
}


PILLARS = {"basalt", "polished_basalt"}
NATIVE_BLOCKS = {"bell", "heavy_core"} | PILLARS


def cuboid(lo, hi, faces):
    return {"from": lo, "to": hi, "faces": faces}


def face(texture, uv, rotation=0):
    return {"texture": "#" + texture, "uv": uv, "rotation": rotation}


def frame(lo, hi, material, cap, sides, cap_turns=(0, 0)):
    faces = {d: face(material, rect) for d, rect in zip(("west", "east", "north", "south"), sides)}
    for d, turns in zip(("down", "up"), cap_turns):
        faces[d] = face(material, cap, 90 * turns)
    return cuboid(lo, hi, faces)


def bell_body(pivot, textures, aliases):
    elements = []
    # The body and lip share a 32x32 entity sheet. Crop square atlas tiles before
    # resampling so the small faces retain their original texels at 16px atlas resolution.
    for half, bottom, top, v in ((3, -6, 1, 0), (4, -8, -6, 13)):
        w, h = 2 * half, top - bottom
        faces = {}
        for direction, u, y, height, reverse in (
            ("east", 2 * w, v + w, h, True), ("west", 0, v + w, h, True),
            ("north", w, v + w, h, True), ("south", 3 * w, v + w, h, True),
            ("down", w, v, w, False), ("up", 2 * w, v, w, False),
        ):
            key = f"bell_{w}_{direction}"
            crop = ",".join(str(a / 32) for a in (u, y, u + 8, y + 8))
            aliases["native/" + key] = "textures/entity/bell/bell#" + crop
            textures[key] = "native/" + key
            if direction == "up":
                uv = (0, 2 * w, 2 * w, 0)
            elif reverse:
                uv = (2 * w, 2 * height, 0, 0)
            else:
                uv = (0, 0, 2 * w, 2 * height)
            faces[direction] = face(key, uv)
        elements.append(cuboid((8 - half, pivot + bottom, 8 - half),
                               (8 + half, pivot + top, 8 + half), faces))
    return elements


def native_model(name, state, aliases):
    aliases.update(TEXTURES)
    if name == "heavy_core":
        rects = {"up": (0, 0, 8, 8), "down": (8, 8, 16, 0)}
        return {"textures": {"core": "native/heavy_core"}, "elements": [
            cuboid((4, 0, 4), (12, 8, 12), {
                d: face("core", rects.get(d, (0, 8, 8, 16)))
                for d in ("down", "up", "west", "east", "north", "south")
            })]}

    if name in PILLARS:
        textures = {}
        for kind in ("top", "side"):
            key = f"native/{name}_{kind}"
            aliases[key] = f"textures/blocks/{name}_{kind}"
            textures[kind] = key
        faces = {}
        for direction in ("down", "up", "north", "south", "west", "east"):
            faces[direction] = {
                **face("top" if direction in ("up", "down") else "side", (0, 0, 16, 16)),
                "cullface": direction,
            }
        return {"textures": textures, "elements": [cuboid((0, 0, 0), (16, 16, 16), faces)]}

    attachment, direction = state["attachment"], state["direction"]
    odd = direction % 2
    near, far, end = (2, 3, 14, 5), (2, 2, 14, 4), (5, 4, 7, 6)
    if attachment == "standing":
        thin, wide, cap = (0, 3, 2, 16), (0, 3, 4, 16), (0, 0, 2, 4)
        far_end = (0, 3, 4, 16)
        parts = [
            frame((6, 0, p), (10, 13, p + 2), "stone", cap, (thin, thin, wide, wide), (1, 1))
            if odd else frame((p, 0, 6), (p + 2, 13, 10), "stone", cap, (wide, wide, thin, thin))
            for p in (0, 14)
        ]
        if odd:
            parts.append(frame((7, 10, 2), (9, 12, 14), "wood", near, (near, far, far_end, far),
                               (2, 1) if direction == 1 else (1, 2)))
        else:
            parts.append(frame((2, 10, 7), (14, 12, 9), "wood", near, (far_end, far, far, near),
                               (3, 3) if direction == 2 else (0, 0)))
    elif attachment == "hanging":
        parts = [frame((7, 13, 7), (9, 16, 9), "wood", (1, 3, 3, 5),
                       ((4, 2, 6, 5), (1, 2, 3, 5), (7, 2, 9, 5), (6, 2, 8, 5)))]
    else:
        low, high = 0, 16
        sides = (end, end, near, far) if odd else (near, far, end, end)
        if attachment == "side":
            low, high = (0, 13) if direction in (0, 3) else (3, 16)
            end = (2, 0, 4, 2)
            sides = {
                0: (far, near, end, end), 1: (end, end, far, near),
                2: (near, far, end, end), 3: (end, end, near, far),
            }[direction]
        lo, hi = ((low, 13, 7), (high, 15, 9)) if odd else ((7, 13, low), (9, 15, high))
        turns = ((1, 2), (0, 0), (2, 1), (3, 3))[direction]
        parts = [frame(lo, hi, "wood", near, sides, turns)]

    textures = {"stone": "native/bell_stone", "wood": "native/bell_wood"}
    return {"textures": textures, "elements": parts + bell_body(9.024 if attachment == "standing" else 12, textures, aliases)}
