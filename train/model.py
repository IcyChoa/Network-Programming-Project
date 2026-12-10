"""
Policy-value network and its export for the C server.

Weights file (little-endian), read by the server's C forward pass:

    char[4]  "OTHN"
    int32    version (1)
    int32    channels C
    int32    residual blocks R
    int32    number of floats that follow
    float32  tensors, each in PyTorch layout, in this order:
               inp.weight [C,4,3,3]   inp.bias [C]
               R times:   c1.weight [C,C,3,3]  c1.bias [C]  c2.weight [C,C,3,3]  c2.bias [C]
               p_conv.weight [2,C,1,1]  p_conv.bias [2]
               p_fc.weight   [64,128]   p_fc.bias   [64]
               v_conv.weight [1,C,1,1]  v_conv.bias [1]
               v_fc1.weight  [64,64]    v_fc1.bias  [64]
               v_fc2.weight  [1,64]     v_fc2.bias  [1]

Parity samples file, for the C test that checks the C forward pass matches:

    char[4]  "OTHS"
    int32    version (1)
    int32    n
    int8     boards [n,64]      (BLACK 0, WHITE 1, EMPTY 2; square = row*8+col)
    int32    color to move [n]
    float32  logits [n,64]      (raw, before masking illegal moves)
    float32  values [n]
"""

import copy
import os
import struct

import numpy as np
import torch
import torch.nn as nn
import torch.nn.functional as F

from othello_env import encode, random_positions

N_PLANES = 4


class Block(nn.Module):
    def __init__(self, ch):
        super().__init__()
        self.c1 = nn.Conv2d(ch, ch, 3, padding=1)
        self.c2 = nn.Conv2d(ch, ch, 3, padding=1)

    def forward(self, x):
        return F.relu(x + self.c2(F.relu(self.c1(x))))


class OthelloNet(nn.Module):
    """Input (N, 4, 8, 8) from the side to move: my stones, opponent's, legal moves, ones.
    Returns 64 move logits (square = row*8+col; illegal ones set to -1e9 when a mask
    is given) and a value in (-1, 1): the expected result for the side to move."""

    def __init__(self, channels=64, blocks=3):
        super().__init__()
        self.channels, self.n_blocks = channels, blocks
        self.inp = nn.Conv2d(N_PLANES, channels, 3, padding=1)
        self.blocks = nn.Sequential(*[Block(channels) for _ in range(blocks)])
        self.p_conv = nn.Conv2d(channels, 2, 1)
        self.p_fc = nn.Linear(2 * 64, 64)
        self.v_conv = nn.Conv2d(channels, 1, 1)
        self.v_fc1 = nn.Linear(64, 64)
        self.v_fc2 = nn.Linear(64, 1)
        # start close to a uniform policy, as usual for PPO
        nn.init.orthogonal_(self.p_fc.weight, gain=0.01)
        nn.init.zeros_(self.p_fc.bias)

    def forward(self, x, mask=None):
        h = self.blocks(F.relu(self.inp(x)))
        p = F.relu(self.p_conv(h)).flatten(1)          # index = channel*64 + row*8 + col
        logits = self.p_fc(p)
        if mask is not None:
            logits = logits.masked_fill(~mask, -1e9)
        v = F.relu(self.v_conv(h)).flatten(1)
        v = torch.tanh(self.v_fc2(F.relu(self.v_fc1(v)))).squeeze(1)
        return logits, v

    def export_order(self):
        ts = [self.inp.weight, self.inp.bias]
        for b in self.blocks:
            ts += [b.c1.weight, b.c1.bias, b.c2.weight, b.c2.bias]
        ts += [self.p_conv.weight, self.p_conv.bias, self.p_fc.weight, self.p_fc.bias,
               self.v_conv.weight, self.v_conv.bias, self.v_fc1.weight, self.v_fc1.bias,
               self.v_fc2.weight, self.v_fc2.bias]
        assert len(ts) == len(list(self.parameters()))
        return ts


def _write_atomic(path, data):
    tmp = f"{path}.tmp"
    with open(tmp, "wb") as f:
        f.write(data)
    os.replace(tmp, path)


def export_weights(net, path):
    arrays = [t.detach().cpu().float().numpy().astype("<f4").ravel() for t in net.export_order()]
    flat = np.concatenate(arrays)
    header = struct.pack("<4siiii", b"OTHN", 1, net.channels, net.n_blocks, flat.size)
    _write_atomic(path, header + flat.tobytes())


@torch.no_grad()
def export_samples(net, rules, path, rng, n=128):
    boards, colors = random_positions(rules, n, rng)
    obs, _ = encode(boards, colors, rules.flips(boards, np.arange(n), colors))
    # plain float32 on the CPU: GPU TF32 results would differ from the C forward pass by ~1e-3
    cpu_net = copy.deepcopy(net).float().cpu()
    logits, v = cpu_net(torch.as_tensor(obs))
    data = (struct.pack("<4sii", b"OTHS", 1, n) + boards.tobytes()
            + colors.astype("<i4").tobytes()
            + logits.cpu().numpy().astype("<f4").tobytes()
            + v.cpu().numpy().astype("<f4").tobytes())
    _write_atomic(path, data)
