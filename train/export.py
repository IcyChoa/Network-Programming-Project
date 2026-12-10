"""
Export a trained network for the server.

    python train/export.py run1      # runs/run1/ckpt.pt -> models/othello_net.bin
                                     #                    + models/othello_net_samples.bin
"""

import argparse
from pathlib import Path

import numpy as np
import torch

from model import OthelloNet, export_samples, export_weights
from othello_env import ROOT, Rules


def main():
    p = argparse.ArgumentParser(description=__doc__,
                                formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("run", help="name of the run under runs/")
    p.add_argument("--out", default=str(ROOT / "models"))
    a = p.parse_args()

    ckpt = torch.load(ROOT / "runs" / a.run / "ckpt.pt", map_location="cpu", weights_only=True)
    net = OthelloNet(ckpt["args"]["channels"], ckpt["args"]["blocks"])
    net.load_state_dict(ckpt["net"])
    net.eval()

    out = Path(a.out)
    out.mkdir(parents=True, exist_ok=True)
    export_weights(net, out / "othello_net.bin")
    export_samples(net, Rules(), out / "othello_net_samples.bin", np.random.default_rng(0))
    print(f"{a.run} (iteration {ckpt['iter']}) -> {out}")


if __name__ == "__main__":
    main()
