#!/usr/bin/env python3
"""Convert the OpenCV Zoo ONNX models into the flat weight files embedded in the plugin.

    pip install numpy onnx
    python tools/convert_models.py face_detection_yunet_2023mar.onnx \
                                   face_recognition_sface_2021dec.onnx  models/

The converted files are committed, so this is only needed to reproduce or update them.

yunet.fbw : float32 weights. The four 1x1 prediction heads per level (cls 1, box 4,
            obj 1, landmarks 10) are merged into one 16-channel head.
sface.fbw : int8 weights with one float32 scale per output channel (4x smaller).
            Batch norms are folded into the neighbouring convolutions. Pointwise and
            fully connected weights are stored in the order the kernels read them:
            panels of 16 outputs, each [in][16].
Other pointwise weights are stored [out][in], depthwise ones [channel][9].
"""
import sys
import numpy as np
import onnx
from onnx import numpy_helper


def load(path):
    g = onnx.load(path).graph
    return g, {i.name: numpy_helper.to_array(i).astype(np.float32) for i in g.initializer}


def convert_yunet(src, dst):
    g, w = load(src)
    out = []
    convs = [n for n in g.node if n.op_type == "Conv"]
    backbone = [n for n in convs if "multi_level" not in n.input[1]]
    # The final depthwise weights of each backbone block have numeric names, so a
    # pointwise conv directly followed by a depthwise one is already in graph order.
    assert len(backbone) == 1 + 2 * 14, len(backbone)
    for n in backbone:
        out += [w[n.input[1]].ravel(), w[n.input[2]].ravel()]
    for lvl in range(3):
        pw, pb, dw, db = [], [], [], []
        for head in ("cls", "bbox", "obj", "kps"):
            def get(part):
                m = [k for k in w if f"multi_level_{head}.{lvl}.{part}" in k]
                assert len(m) == 1, (head, part, m)
                return w[m[0]]
            pw.append(get("conv1.weight").reshape(-1, 64)); pb.append(get("conv1.bias"))
            dw.append(get("conv2.weight").reshape(-1, 9)); db.append(get("conv2.bias"))
        out += [np.concatenate(a).ravel() for a in (pw, pb, dw, db)]
    data = np.concatenate(out).astype("<f4")
    open(dst, "wb").write(b"FBWYUN01" + data.tobytes())
    print(dst, data.size, "floats")


def convert_sface(src, dst):
    g, w = load(src)
    nodes = list(g.node)
    sub = float(w[nodes[0].input[1]].ravel()[0]); mul = float(w[nodes[1].input[1]].ravel()[0])
    f32, i8 = [np.array([sub, mul], np.float32)], []

    def bn(n):
        eps = [a.f for a in n.attribute if a.name == "epsilon"][0]
        gamma, beta, mean, var = (w[x] for x in n.input[1:5])
        s = gamma / np.sqrt(var + eps)
        return s, beta - mean * s

    def quant(m):  # [out, in]
        s = np.abs(m).max(1) / 127.0
        s[s == 0] = 1.0
        return s.astype(np.float32), np.clip(np.rint(m / s[:, None]), -127, 127).astype(np.int8)

    def panels(q):
        return q.reshape(-1, 16, q.shape[1]).transpose(0, 2, 1).ravel()

    i = 2
    while nodes[i].op_type == "Conv":
        conv, norm, prelu = nodes[i:i + 3]
        s, b = bn(norm)
        k = w[conv.input[1]]
        k = k.reshape(k.shape[0], -1) * s[:, None]
        scale, q = quant(k)
        f32 += [scale, b, w[prelu.input[1]].ravel()]
        i8.append(panels(q) if k.shape[1] not in (9, 27) else q.ravel())
        i += 3
    s1, b1 = bn(nodes[i])
    gemm = next(n for n in nodes if n.op_type == "Gemm")
    s2, b2 = bn(nodes[-1])
    fc, fb = w[gemm.input[1]].reshape(128, 1024, 49), w[gemm.input[2]]
    bias = (fb + np.einsum("ock,c->o", fc, b1)) * s2 + b2
    fc = (fc * s1[None, :, None] * s2[:, None, None]).transpose(0, 2, 1).reshape(128, -1)  # NHWC order
    scale, q = quant(fc)
    f32 += [scale, bias]
    i8.append(panels(q))
    f = np.concatenate(f32).astype("<f4")
    q = np.concatenate(i8)
    open(dst, "wb").write(b"FBWSFA02" + np.array([f.size, q.size], "<u4").tobytes() + f.tobytes() + q.tobytes())
    print(dst, f.size, "floats", q.size, "int8")


if __name__ == "__main__":
    convert_yunet(sys.argv[1], sys.argv[3] + "/yunet.fbw")
    convert_sface(sys.argv[2], sys.argv[3] + "/sface.fbw")
