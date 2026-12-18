import json, math, os, struct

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
            res[c*4+r] = sum(a[k*4+r] * b[c*4+k] for k in range(4))
    return res

def node_matrix(node):
    if "matrix" in node:
        return list(node["matrix"])
    tx, ty, tz = node.get("translation", [0.0, 0.0, 0.0])
    qx, qy, qz, qw = node.get("rotation", [0.0, 0.0, 0.0, 1.0])
    sx, sy, sz = node.get("scale", [1.0, 1.0, 1.0])
    xx, yy, zz = qx*qx, qy*qy, qz*qz
    xy, xz, yz = qx*qy, qx*qz, qy*qz
    wx, wy, wz = qw*qx, qw*qy, qw*qz
    return [
        (1 - 2*(yy+zz))*sx, 2*(xy+wz)*sx,     2*(xz-wy)*sx,     0.0,
        2*(xy-wz)*sy,       (1 - 2*(xx+zz))*sy, 2*(yz+wx)*sy,   0.0,
        2*(xz+wy)*sz,       2*(yz-wx)*sz,     (1 - 2*(xx+yy))*sz, 0.0,
        tx, ty, tz, 1.0
    ]

def xform(m, v):
    return (
        m[0]*v[0] + m[4]*v[1] + m[8]*v[2]  + m[12],
        m[1]*v[0] + m[5]*v[1] + m[9]*v[2]  + m[13],
        m[2]*v[0] + m[6]*v[1] + m[10]*v[2] + m[14],
    )

def read_accessor(gltf, bin_data, idx):
    acc = gltf["accessors"][idx]
    bv = gltf["bufferViews"][acc["bufferView"]]
    offset = bv.get("byteOffset", 0) + acc.get("byteOffset", 0)
    stride = bv.get("byteStride", 0)
    cnt = acc["count"]
    ct = acc["componentType"]
    t = acc["type"]
    ncomp = {"SCALAR":1, "VEC2":2, "VEC3":3, "VEC4":4}[t]
    fmt_map = {5120:("b",1), 5121:("B",1), 5122:("h",2), 5123:("H",2), 5125:("I",4), 5126:("f",4)}
    fchar, fsz = fmt_map[ct]
    if stride == 0:
        stride = ncomp * fsz
    out = []
    for i in range(cnt):
        pos = offset + i * stride
        vals = struct.unpack_from("<" + fchar*ncomp, bin_data, pos)
        if ct == 5121 and acc.get("normalized"):
            vals = tuple(v/255.0 for v in vals)
        elif ct == 5123 and acc.get("normalized"):
            vals = tuple(v/65535.0 for v in vals)
        out.append(vals[0] if ncomp == 1 else vals)
        return out


def load_glb(path):
    with open(path, "rb") as f:
        data = f.read() 
    magic, ver, length = struct.unpack_from("<III", data, 0)
    if magic != 0x46546C67:
        raise RuntimeError("Not a valid GLB")
    pos = 12
    gltf, bin_data = None, b""
    while pos < len(data):
        clen, ctype = struct.unpack_from("<II", data, pos)
        chunk = data[pos+8:pos+8+clen]
        if ctype == 0x4E4F534A:
            gltf = json.loads(chunk.decode("utf-8"))
        elif ctype == 0x004E4942:
            bin_data = chunk
        pos += 8 + clen

    nodes = gltf.get("nodes", [])
    scenes = gltf.get("scenes", [{"nodes": list(range(len(nodes)))}])
    root_nodes = scenes[gltf.get("scene", 0)].get("nodes", [])
    ident = [1,0,0,0, 0,1,0,0, 0,0,1,0, 0,0,0,1]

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
                pos_arr = read_accessor(gltf, bin_data, attrs["POSITION"])
                cols = read_accessor(gltf, bin_data, attrs["COLOR_0"]) if "COLOR_0" in attrs else None
                if "indices" in prim:
                    idx_arr = read_accessor(gltf, bin_data, prim["indices"])
                else:
                    idx_arr = list(range(len(pos_arr)))

                mat_col = (200, 40, 40)
                mat_name = ""
                if "material" in prim and "materials" in gltf:
                    mat = gltf["materials"][prim["material"]]
                    mat_name = mat.get("name", "").lower()
                    pbr = mat.get("pbrMetallicRoughness", {})
                    bc = pbr.get("baseColorFactor", [0.8, 0.8, 0.8, 1.0])
                    mat_col = (int(bc[0]*255), int(bc[1]*255), int(bc[2]*255))

                tag = "body"
                check = full_name + " " + mat_name
                if any(k in check for k in ("wheel", "tire", "tyre", "rim", "rueda", "pneu")):
                    tag = "wheel"
                elif any(k in check for k in ("brake", "tail", "rear_light", "backlight", "stoplight")):
                    tag = "brake"

                for i in range(0, len(idx_arr) - 2, 3):
                    i0, i1, i2 = idx_arr[i], idx_arr[i+1], idx_arr[i+2]
                    v0 = xform(m, pos_arr[i0])
                    v1 = xform(m, pos_arr[i1])
                    v2 = xform(m, pos_arr[i2])
                    c = mat_col
                    if cols:
                        c0 = cols[i0]
                        c = (int(c0[0]*255), int(c0[1]*255), int(c0[2]*255))
                    rgb = 0xFF000000 | (min(255,c[0])<<16) | (min(255,c[1])<<8) | min(255,c[2])
                    raw_tris.append((tag, v0, v1, v2, rgb))

        for ch in node.get("children", []):
            visit(ch, m)

    for r in root_nodes:
        visit(r, ident)

    if not raw_tris:
        write_fallback()
        return

    xs = [v[0] for t in raw_tris for v in t[1:4]]
    ys = [v[1] for t in raw_tris for v in t[1:4]]
    zs = [v[2] for t in raw_tris for v in t[1:4]]
    rx, ry, rz = max(xs)-min(xs), max(ys)-min(ys), max(zs)-min(zs)
    swap_xz = rx > rz * 1.15

    norm_tris = []
    for tag, v0, v1, v2, rgb in raw_tris:
        if swap_xz:
            v0 = (-v0[2], v0[1], v0[0])
            v1 = (-v1[2], v1[1], v1[0])
            v2 = (-v2[2], v2[1], v2[0])
        norm_tris.append((tag, v0, v1, v2, rgb))

    xs = [v[0] for t in norm_tris for v in t[1:4]]
    ys = [v[1] for t in norm_tris for v in t[1:4]]
    zs = [v[2] for t in norm_tris for v in t[1:4]]
    cx, miny, cz = (min(xs)+max(xs))*0.5, min(ys), (min(zs)+max(zs))*0.5
    length = max(0.001, max(zs) - min(zs))
    scale = 4.0 / length

    if len(norm_tris) > MAX_TRIS:
        step = len(norm_tris) / float(MAX_TRIS)
        norm_tris = [norm_tris[int(i * step)] for i in range(MAX_TRIS)]

    body, brakes = [], []
    wheels = [[], [], [], []]

    for tag, v0, v1, v2, rgb in norm_tris:
        sv = []
        for vx, vy, vz in (v0, v1, v2):
            sv.append(((vx-cx)*scale, (vy-miny)*scale, (vz-cz)*scale))
        tri = (sv[0], sv[1], sv[2], rgb)
        if tag == "brake":
            brakes.append(tri)
        elif tag == "wheel":
            mx = (sv[0][0]+sv[1][0]+sv[2][0])/3.0
            mz = (sv[0][2]+sv[1][2]+sv[2][2])/3.0
            wi = (0 if mx < 0 else 1) + (0 if mz >= 0 else 2)
            wheels[wi].append(tri)
        else:
            body.append(tri)

    pivots = [[0.0,0.0,0.0] for _ in range(4)]
    for wi in range(4):
        if wheels[wi]:
            wxs = [v[0] for t in wheels[wi] for v in t[:3]]
            wys = [v[1] for t in wheels[wi] for v in t[:3]]
            wzs = [v[2] for t in wheels[wi] for v in t[:3]]
            px = (min(wxs)+max(wxs))*0.5
            py = (min(wys)+max(wys))*0.5
            pz = (min(wzs)+max(wzs))*0.5
            pivots[wi] = [px, py, pz]
            wheels[wi] = [((t[0][0]-px,t[0][1]-py,t[0][2]-pz),
                           (t[1][0]-px,t[1][1]-py,t[1][2]-pz),
                           (t[2][0]-px,t[2][1]-py,t[2][2]-pz), t[3]) for t in wheels[wi]]

    all_x = [v[0] for t in body+brakes for v in t[:3]] or [-0.9, 0.9]
    all_y = [v[1] for t in body+brakes for v in t[:3]] or [0.2, 1.2]
    all_z = [v[2] for t in body+brakes for v in t[:3]] or [-2.0, 2.0]

    os.makedirs("source", exist_ok=True)
    with open(OUT_FILE, "w") as f:
        f.write("#pragma once\nstruct CarTri { float x0,y0,z0, x1,y1,z1, x2,y2,z2; u32 col; };\n")
        f.write("static const bool HAS_GLB_BODY = true;\n")

        def dump_arr(name, arr):
            f.write(f"static const CarTri {name}[{max(1,len(arr))}] = {{\n")
            if not arr:
                f.write("  {0,0,0,0,0,0,0,0,0,0}\n")
            for v0,v1,v2,rgb in arr:
                f.write(f"  {{{v0[0]:.4f}f,{v0[1]:.4f}f,{v0[2]:.4f}f,{v1[0]:.4f}f,{v1[1]:.4f}f,{v1[2]:.4f}f,{v2[0]:.4f}f,{v2[1]:.4f}f,{v2[2]:.4f}f,0x{rgb:08X}u}},\n")
            f.write("};\n")

        f.write(f"static const int GLB_BODY_COUNT = {len(body)};\n")
        dump_arr("glbBodyTris", body)
        for wi in range(4):
            dump_arr(f"glbWheel{wi}", wheels[wi])
        f.write(f"static const int GLB_WHEEL_COUNT[4] = {{{len(wheels[0])},{len(wheels[1])},{len(wheels[2])},{len(wheels[3])}}};\n")
        f.write("static const CarTri* const glbWheelTris[4] = {glbWheel0,glbWheel1,glbWheel2,glbWheel3};\n")
        f.write("static const float glbWheelPivot[4][3] = {\n")
        for p in pivots:
            f.write(f"  {{{p[0]:.4f}f,{p[1]:.4f}f,{p[2]:.4f}f}},\n")
        f.write("};\n")
        f.write(f"static const int GLB_BRAKE_COUNT = {len(brakes)};\n")
        dump_arr("glbBrakeTris", brakes)
        f.write(f"static const float glbRearZ = {min(all_z):.4f}f;\n")
                f.write(f"static const float glbRearX = {(max(all_x) - min(all_x)) * 0.33:.4f}f;\n")
        f.write(f"static const float glbRearY = {min(all_y) + (max(all_y) - min(all_y)) * 0.42:.4f}f;\n")
        f.write(f"static const float glbRearY = {min(all_y)+(max(all_y)-min(all_y))*0.42f:.4f}f;\n")

if __name__ == "__main__":
    glbs = [os.path.join("assets", x) for x in os.listdir("assets") if x.lower().endswith(".glb")] if os.path.isdir("assets") else []
    if glbs:
        load_glb(glbs[0])
    else:
        write_fallback()
