"""Convert an extracted *official* google/yamnet/1 TensorFlow SavedModel, entirely offline.

Obtain the TensorFlow 2 SavedModel from https://tfhub.dev/google/yamnet/1
(also https://www.kaggle.com/models/google/yamnet/tensorFlow2/yamnet).
Use its assets/yamnet_class_map.csv or Google's matching class map:
https://github.com/tensorflow/models/blob/master/research/audioset/yamnet/yamnet_class_map.csv

With TensorFlow and NumPy installed: python tools/convert_yamnet.py C:/path/to/yamnet
The output contains little-endian float32 HWIO kernels with inference batch normalisation
folded into weights and biases. A parity check against the loaded SavedModel precedes installation.
"""
import argparse
import csv
import os
from pathlib import Path
import re
import struct
import tempfile

import numpy as np
import tensorflow as tf
from tensorflow.core.protobuf import trackable_object_graph_pb2


def convert(args):
    root = args.saved_model
    model = tf.saved_model.load(str(root))
    csv_file = args.class_map or root / "assets" / "yamnet_class_map.csv"
    with csv_file.open(encoding="utf-8-sig", newline="") as handle:
        rows = sorted(csv.DictReader(handle), key=lambda row: int(row["index"]))
    if [int(row["index"]) for row in rows] != list(range(521)):
        raise ValueError("Expected the official 521-entry YAMNet class map")
    ckpt = tf.train.load_checkpoint(str(root / "variables" / "variables"))
    graph = trackable_object_graph_pb2.TrackableObjectGraph()
    graph.ParseFromString(ckpt.get_tensor("_CHECKPOINTABLE_OBJECT_GRAPH"))
    variables = {a.full_name: ckpt.get_tensor(a.checkpoint_key)
                 for node in graph.nodes for a in node.attributes if a.name == "VARIABLE_VALUE"}

    def lookup(pattern, optional=False):
        hits = [v for name, v in variables.items() if re.search(pattern, name)]
        if not hits and optional:
            return None
        if len(hits) != 1:
            raise ValueError(f"Expected one tensor matching {pattern}, found {len(hits)}. "
                             "Use Google's TensorFlow 2 YAMNet v1 SavedModel.")
        return hits[0]

    layers = []
    strides = [2, 1, 2, 1, 2, 1, 2, 1, 1, 1, 1, 1, 2, 1]
    for stage, stride in enumerate(strides, 1):
        for kind, block, step in ([(0, "conv", stride)] if stage == 1 else
                                  [(1, "depthwise_conv", stride), (2, "pointwise_conv", 1)]):
            prefix = rf"(?:^|/)layer{stage}[/_]{block}[/_]"
            w = lookup(prefix + r"(?:depthwise_)?kernel$")
            if kind == 1:
                if w.shape[-1] != 1:
                    raise ValueError("Unsupported depth multiplier")
                w = w[..., 0]
            mean = lookup(prefix + ".*moving_mean$")
            var = lookup(prefix + ".*moving_variance$")
            beta = lookup(prefix + ".*beta$")
            gamma = lookup(prefix + ".*gamma$", optional=True)
            scale = (1 if gamma is None else gamma) / np.sqrt(var + 1.e-4)
            ci, co = (w.shape[-1], w.shape[-1]) if kind == 1 else w.shape[-2:]
            layers.append((kind, ci, co, step, w * scale, beta - mean * scale))
    w = lookup(r"(?:^|/)(?:logits|dense)(?:/|_)kernel$")
    bias = lookup(r"(?:^|/)(?:logits|dense)(?:/|_)bias$")
    layers.append((3, *w.shape, 1, w, bias))
    # The released model returns its own log-mel patch, giving an independent parity oracle.
    rng = np.random.default_rng(972)
    wave = tf.convert_to_tensor(rng.normal(0, .12, 15600).astype("float32"))
    expected, _, mel = model(wave)
    x = tf.reshape(mel[:96], (1, 96, 64, 1))
    for kind, ci, co, stride, w, b in layers:
        if kind == 3:
            x = tf.math.sigmoid(tf.reduce_mean(x, (1, 2)) @ w + b)
        else:
            op = tf.nn.depthwise_conv2d if kind == 1 else tf.nn.conv2d
            x = tf.nn.relu(op(x, w[..., None] if kind == 1 else w,
                              [1, stride, stride, 1], "SAME") + b)
    np.testing.assert_allclose(x.numpy()[0], expected.numpy()[0], rtol=8e-4, atol=2e-5)
    args.out.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=args.out) as stage:
        binary = Path(stage) / "yamnet.bin"
        with binary.open("wb") as f:
            f.write(b"QZYAM001" + struct.pack("<II", len(rows), len(layers)))
            for row in rows:
                label = row["display_name"].encode("utf-8")
                f.write(struct.pack("<I", len(label)) + label)
            for kind, ci, co, stride, w, b in layers:
                f.write(struct.pack("<4I", kind, ci, co, stride))
                for a in (w, b):
                    if not np.isfinite(a).all():
                        raise ValueError("Non-finite parameter")
                    f.write(np.asarray(a, dtype="<f4").tobytes(order="C"))
        staged_csv = Path(stage) / "yamnet_class_map.csv"
        staged_csv.write_bytes(csv_file.read_bytes())
        os.replace(staged_csv, args.out / staged_csv.name)
        os.replace(binary, args.out / binary.name)
    print(f"Parity check passed. Installed Google YAMNet (Apache-2.0) into {args.out}")


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("saved_model", type=Path)
    parser.add_argument("--class-map", type=Path)
    parser.add_argument("--out", type=Path, default=Path.home() / ".qianzou" / "models")
    convert(parser.parse_args())
