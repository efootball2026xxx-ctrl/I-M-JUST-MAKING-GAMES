import json
import math
import os
import struct

OUT_FILE = "source/car_model.h"
MAX_TRIS = 6000


def write_fallback():
    os.makedirs("source", exist_ok=True)
    with open(OUT_FILE, "w") as f:
        f.write("""#pragma once
struct CarTri { float x0,y0,z0, x1,y1,z1, x2,y2,z2; u32 col; };
static const bool HAS_GLB_BODY = false;
static const int GLB_BODY_COUNT = 0;
static const CarTri glbBodyTris[1] = {{0}};
static const int GLB_WHEEL_COUNT[4] = {0,0,0,0};
static const CarTri* const glbWheelTris[4] = {0,0,0,0};
static const float glbWheelPivot[4][3] = {{0}};
static const int GLB_BRAKE_COUNT = 0;
static const CarTri glbBrakeTris[1] = {{0}};
static const float glbRearZ = -1.96f;
static const float glbRearX = 0.65f;
static const float glbRearY = 0.62f;
""")


def mat_mul(a, b):
    res = [0.0] * 16
    for c in range(4):
        for r in range(4):
            res[c * 4 + r] = sum(
                a[k * 4 + r] * b[c * 4 + k]
                for k in range(4)
            )
    return res


def node_matrix(node):
    if "matrix" in node:
        return list(node["matrix"])

    tx, ty, tz = node.get(
        "translation",
        [0.0, 0.0, 0.0]
    )
    qx, qy, qz, qw = node.get(
        "rotation",
        [0.0, 0.0, 0.0, 1.0]
    )
    sx, sy, sz = node.get(
        "scale",
        [1.0, 1.0, 1.0]
    )

    xx = qx * qx
    yy = qy * qy
    zz = qz * qz
    xy = qx * qy
    xz = qx * qz
    yz = qy * qz
    wx = qw * qx
    wy = qw * qy
    wz = qw * qz

    return [
        (1 - 2 * (yy + zz)) * sx,
        2 * (xy + wz) * sx,
        2 * (xz - wy) * sx,
        0.0,

        2 * (xy - wz) * sy,
        (1 - 2 * (xx + zz)) * sy,
        2 * (yz + wx) * sy,
        0.0,

        2 * (xz + wy) * sz,
        2 * (yz - wx) * sz,
        (1 - 2 * (xx + yy)) * sz,
        0.0,

        tx,
        ty,
        tz,
        1.0
    ]


def xform(m, v):
    return (
        m[0] * v[0]
        + m[4] * v[1]
        + m[8] * v[2]
        + m[12],

        m[1] * v[0]
        + m[5] * v[1]
        + m[9] * v[2]
        + m[13],

        m[2] * v[0]
        + m[6] * v[1]
        + m[10] * v[2]
        + m[14]
    )


def read_accessor(gltf, bin_data, idx):
    acc = gltf["accessors"][idx]
    bv = gltf["bufferViews"][acc["bufferView"]]

    offset = (
        bv.get("byteOffset", 0)
        + acc.get("byteOffset", 0)
    )
    stride = bv.get("byteStride", 0)
    cnt = acc["count"]
    ct = acc["componentType"]
    accessor_type = acc["type"]

    ncomp = {
        "SCALAR": 1,
        "VEC2": 2,
        "VEC3": 3,
        "VEC4": 4
    }[accessor_type]

    fmt_map = {
        5120: ("b", 1),
        5121: ("B", 1),
        5122: ("h", 2),
        5123: ("H", 2),
        5125: ("I", 4),
        5126: ("f", 4)
    }

    fchar, fsz = fmt_map[ct]

    if stride == 0:
        stride = ncomp * fsz

    out = []

    for i in range(cnt):
        pos = offset + i * stride
        vals = struct.unpack_from(
            "<" + fchar * ncomp,
            bin_data,
            pos
        )

        if ct == 5121 and acc.get("normalized"):
            vals = tuple(v / 255.0 for v in vals)
        elif ct == 5123 and acc.get("normalized"):
            vals = tuple(v / 65535.0 for v in vals)

        if ncomp == 1:
            out.append(vals[0])
        else:
            out.append(vals)

    return out


def load_glb(path):
    with open(path, "rb") as f:
        data = f.read()

    magic, ver, length = struct.unpack_from(
        "<III",
        data,
        0
    )

    if magic != 0x46546C67:
        raise RuntimeError("Not a valid GLB")

    pos = 12
    gltf = None
    bin_data = b""

    while pos < len(data):
        clen, ctype = struct.unpack_from(
            "<II",
            data,
            pos
        )

        chunk = data[pos + 8:pos + 8 + clen]

        if ctype == 0x4E4F534A:
            gltf = json.loads(chunk.decode("utf-8"))
        elif ctype == 0x004E4942:
            bin_data = chunk

        pos += 8 + clen

    if gltf is None:
        raise RuntimeError("GLB has no JSON chunk")

    nodes = gltf.get("nodes", [])
    scenes = gltf.get(
        "scenes",
        [{"nodes": list(range(len(nodes)))}]
    )
    root_nodes = scenes[
        gltf.get("scene", 0)
    ].get("nodes", [])

    ident = [
        1, 0, 0, 0,
        0, 1, 0, 0,
        0, 0, 1, 0,
        0, 0, 0, 1
    ]

    raw_tris = []

    def visit(nidx, parent_m):
        node = nodes[nidx]
        m = mat_mul(parent_m, node_matrix(node))
        nname = node.get("name", "").lower()

        if "mesh" in node:
            mesh = gltf["meshes"][node["mesh"]]
            mname = mesh.get("name", "").lower()
            full_name = nname + " " + mname

            for prim in mesh.get("primitives", []):
                if prim.get("mode", 4) != 4:
                    continue

                attrs = prim["attributes"]

                if "POSITION" not in attrs:
                    continue

                pos_arr = read_accessor(
                    gltf,
                    bin_data,
                    attrs["POSITION"]
                )

                if "COLOR_0" in attrs:
                    cols = read_accessor(
                        gltf,
                        bin_data,
                        attrs["COLOR_0"]
                    )
                else:
                    cols = None

                if "indices" in prim:
                    idx_arr = read_accessor(
                        gltf,
                        bin_data,
                        prim["indices"]
                    )
                else:
                    idx_arr = list(range(len(pos_arr)))

                mat_col = (200, 40, 40)
                mat_name = ""

                if (
                    "material" in prim
                    and "materials" in gltf
                ):
                    mat = gltf["materials"][
                        prim["material"]
                    ]
                    mat_name = mat.get(
                        "name",
                        ""
                    ).lower()

                    pbr = mat.get(
                        "pbrMetallicRoughness",
                        {}
                    )
                    bc = pbr.get(
                        "baseColorFactor",
                        [0.8, 0.8, 0.8, 1.0]
                    )
                    mat_col = (
                        int(bc[0] * 255),
                        int(bc[1] * 255),
                        int(bc[2] * 255)
                    )

                tag = "body"
                check = full_name + " " + mat_name

                wheel_names = (
                    "wheel",
                    "tire",
                    "tyre",
                    "rim",
                    "rueda",
                    "pneu"
                )
                brake_names = (
                    "brake",
                    "tail",
                    "rear_light",
                    "backlight",
                    "stoplight"
                )

                if any(
                    k in check
                    for k in wheel_names
                ):
                    tag = "wheel"
                elif any(
                    k in check
                    for k in brake_names
                ):
                    tag = "brake"

                for i in range(
                    0,
                    len(idx_arr) - 2,
                    3
                ):
                    i0 = idx_arr[i]
                    i1 = idx_arr[i + 1]
                    i2 = idx_arr[i + 2]

                    v0 = xform(m, pos_arr[i0])
                    v1 = xform(m, pos_arr[i1])
                    v2 = xform(m, pos_arr[i2])

                    c = mat_col

                    if cols:
                        c0 = cols[i0]
                        c = (
                            int(c0[0] * 255),
                            int(c0[1] * 255),
                            int(c0[2] * 255)
                        )

                    red = max(0, min(255, c[0]))
                    green = max(0, min(255, c[1]))
                    blue = max(0, min(255, c[2]))

                    rgb = (
                        0xFF000000
                        | (red << 16)
                        | (green << 8)
                        | blue
                    )

                    raw_tris.append(
                        (tag, v0, v1, v2, rgb)
                    )

        for ch in node.get("children", []):
            visit(ch, m)

            for root in root_nodes:
                visit(root, ident)

    # Change these three numbers to choose the body color.
    # Format: (red, green, blue), each from 0 to 255.
    car_color = (35, 110, 255)  # Blue

    # Removes wheels/tires detected in the GLB.
    remove_wheels = True

    processed_tris = []

    for tag, v0, v1, v2, rgb in raw_tris:
        if remove_wheels and tag == "wheel":
            continue

        if tag == "body":
            red = (rgb >> 16) & 255
            green = (rgb >> 8) & 255
            blue = rgb & 255

            brightness = (red + green + blue) / 3.0
            color_range = (
                max(red, green, blue)
                - min(red, green, blue)
            )

            # Recolor white, silver and gray body panels.
            # Keep dark windows/grilles and colored lights unchanged.
            if brightness > 100 and color_range < 60:
                red, green, blue = car_color
                rgb = (
                    0xFF000000
                    | (red << 16)
                    | (green << 8)
                    | blue
                )

        processed_tris.append(
            (tag, v0, v1, v2, rgb)
        )

    raw_tris = processed_tris

    if not raw_tris:
        write_fallback()
        return

    xs = [
        v[0]
        for tri in raw_tris
        for v in tri[1:4]
    ]
    ys = [
        v[1]
        for tri in raw_tris
        for v in tri[1:4]
    ]
    zs = [
        v[2]
        for tri in raw_tris
        for v in tri[1:4]
    ]

    rx = max(xs) - min(xs)
    ry = max(ys) - min(ys)
    rz = max(zs) - min(zs)
    swap_xz = rx > rz * 1.15

    norm_tris = []

    for tag, v0, v1, v2, rgb in raw_tris:
        if swap_xz:
            v0 = (-v0[2], v0[1], v0[0])
            v1 = (-v1[2], v1[1], v1[0])
            v2 = (-v2[2], v2[1], v2[0])

        norm_tris.append(
            (tag, v0, v1, v2, rgb)
        )

    xs = [
        v[0]
        for tri in norm_tris
        for v in tri[1:4]
    ]
    ys = [
        v[1]
        for tri in norm_tris
        for v in tri[1:4]
    ]
    zs = [
        v[2]
        for tri in norm_tris
        for v in tri[1:4]
    ]

    cx = (min(xs) + max(xs)) * 0.5
    miny = min(ys)
    cz = (min(zs) + max(zs)) * 0.5

    length = max(
        0.001,
        max(zs) - min(zs)
    )
    scale = 4.0 / length

    if len(norm_tris) > MAX_TRIS:
        step = len(norm_tris) / float(MAX_TRIS)
        norm_tris = [
            norm_tris[int(i * step)]
            for i in range(MAX_TRIS)
        ]

    body = []
    brakes = []
    wheels = [[], [], [], []]

    for tag, v0, v1, v2, rgb in norm_tris:
        sv = []

        for vx, vy, vz in (v0, v1, v2):
            sv.append((
                (vx - cx) * scale,
                (vy - miny) * scale,
                (vz - cz) * scale
            ))

        tri = (
            sv[0],
            sv[1],
            sv[2],
            rgb
        )

        if tag == "brake":
            brakes.append(tri)
        elif tag == "wheel":
            mx = (
                sv[0][0]
                + sv[1][0]
                + sv[2][0]
            ) / 3.0

            mz = (
                sv[0][2]
                + sv[1][2]
                + sv[2][2]
            ) / 3.0

            wi = (
                (0 if mx < 0 else 1)
                + (0 if mz >= 0 else 2)
            )
            wheels[wi].append(tri)
        else:
            body.append(tri)

    pivots = [
        [0.0, 0.0, 0.0]
        for _ in range(4)
    ]

    for wi in range(4):
        if wheels[wi]:
            wxs = [
                v[0]
                for tri in wheels[wi]
                for v in tri[:3]
            ]
            wys = [
                v[1]
                for tri in wheels[wi]
                for v in tri[:3]
            ]
            wzs = [
                v[2]
                for tri in wheels[wi]
                for v in tri[:3]
            ]

            px = (min(wxs) + max(wxs)) * 0.5
            py = (min(wys) + max(wys)) * 0.5
            pz = (min(wzs) + max(wzs)) * 0.5

            pivots[wi] = [px, py, pz]

            centered_wheels = []

            for tri in wheels[wi]:
                centered_wheels.append((
                    (
                        tri[0][0] - px,
                        tri[0][1] - py,
                        tri[0][2] - pz
                    ),
                    (
                        tri[1][0] - px,
                        tri[1][1] - py,
                        tri[1][2] - pz
                    ),
                    (
                        tri[2][0] - px,
                        tri[2][1] - py,
                        tri[2][2] - pz
                    ),
                    tri[3]
                ))

            wheels[wi] = centered_wheels

    all_x = [
        v[0]
        for tri in body + brakes
        for v in tri[:3]
    ] or [-0.9, 0.9]

    all_y = [
        v[1]
        for tri in body + brakes
        for v in tri[:3]
    ] or [0.2, 1.2]

    all_z = [
        v[2]
        for tri in body + brakes
        for v in tri[:3]
    ] or [-2.0, 2.0]

    os.makedirs("source", exist_ok=True)

    with open(OUT_FILE, "w") as f:
        f.write(
            "#pragma once\n"
            "struct CarTri { "
            "float x0,y0,z0, x1,y1,z1, x2,y2,z2; "
            "u32 col; };\n"
        )
        f.write(
            "static const bool HAS_GLB_BODY = true;\n"
        )

        def dump_arr(name, arr):
            f.write(
                "static const CarTri "
                + name
                + "["
                + str(max(1, len(arr)))
                + "] = {\n"
            )

            if not arr:
                f.write(
                    "  {0,0,0,0,0,0,0,0,0,0}\n"
                )

            for v0, v1, v2, rgb in arr:
                line = (
                    "  {"
                    + f"{v0[0]:.4f}f,"
                    + f"{v0[1]:.4f}f,"
                    + f"{v0[2]:.4f}f,"
                    + f"{v1[0]:.4f}f,"
                    + f"{v1[1]:.4f}f,"
                    + f"{v1[2]:.4f}f,"
                    + f"{v2[0]:.4f}f,"
                    + f"{v2[1]:.4f}f,"
                    + f"{v2[2]:.4f}f,"
                    + f"0x{rgb:08X}u"
                    + "},\n"
                )
                f.write(line)

            f.write("};\n")

        f.write(
            "static const int GLB_BODY_COUNT = "
            + str(len(body))
            + ";\n"
        )
        dump_arr("glbBodyTris", body)

        for wi in range(4):
            dump_arr(
                "glbWheel" + str(wi),
                wheels[wi]
            )

        wheel_counts = (
            "{"
            + str(len(wheels[0]))
            + ","
            + str(len(wheels[1]))
            + ","
            + str(len(wheels[2]))
            + ","
            + str(len(wheels[3]))
            + "}"
        )

        f.write(
            "static const int GLB_WHEEL_COUNT[4] = "
            + wheel_counts
            + ";\n"
        )

        f.write(
            "static const CarTri* const "
            "glbWheelTris[4] = "
            "{glbWheel0,glbWheel1,"
            "glbWheel2,glbWheel3};\n"
        )

        f.write(
            "static const float "
            "glbWheelPivot[4][3] = {\n"
        )

        for pivot in pivots:
            f.write(
                "  {"
                + f"{pivot[0]:.4f}f,"
                + f"{pivot[1]:.4f}f,"
                + f"{pivot[2]:.4f}f"
                + "},\n"
            )

        f.write("};\n")

        f.write(
            "static const int GLB_BRAKE_COUNT = "
            + str(len(brakes))
            + ";\n"
        )
        dump_arr("glbBrakeTris", brakes)

        rear_z = min(all_z)
        rear_x = (
            max(all_x) - min(all_x)
        ) * 0.33
        rear_y = min(all_y) + (
            max(all_y) - min(all_y)
        ) * 0.42

        f.write(
            "static const float glbRearZ = "
            + f"{rear_z:.4f}f"
            + ";\n"
        )
        f.write(
            "static const float glbRearX = "
            + f"{rear_x:.4f}f"
            + ";\n"
        )
        f.write(
            "static const float glbRearY = "
            + f"{rear_y:.4f}f"
            + ";\n"
        )


if __name__ == "__main__":
    if os.path.isdir("assets"):
        glbs = [
            os.path.join("assets", filename)
            for filename in os.listdir("assets")
            if filename.lower().endswith(".glb")
        ]
    else:
        glbs = []

    if glbs:
        load_glb(glbs[0])
    else:
        write_fallback()
