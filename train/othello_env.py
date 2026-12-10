"""
Othello environment for training, built on the server's C rules.

The C rules (common/othello.c + train/env.c) are compiled into a shared library
the first time this module is imported, and again whenever a source changes.
Set CC to choose the compiler (default: gcc).

Boards are int8 arrays of shape (n, 64), square index = row * 8 + col,
values BLACK = 0, WHITE = 1, EMPTY = 2 (same as common/othello.h).
"""

import ctypes
import os
import subprocess
from pathlib import Path

import numpy as np
import torch
from torch.distributions import Categorical

BLACK, WHITE, EMPTY = 0, 1, 2

# Categorical's argument checks force a GPU sync on every call; the masks are built here, so skip them
torch.distributions.Distribution.set_default_validate_args(False)

ROOT = Path(__file__).resolve().parent.parent
_BUILD = ROOT / "train" / "build"
_LIB = _BUILD / ("othello_env.dll" if os.name == "nt" else "libothello_env.so")
_SOURCES = [ROOT / "train" / "env.c", ROOT / "common" / "othello.c"]
_DEPS = _SOURCES + [ROOT / "common" / "othello.h"]


def _build_lib():
    if _LIB.exists() and all(_LIB.stat().st_mtime >= p.stat().st_mtime for p in _DEPS):
        return _LIB
    _BUILD.mkdir(parents=True, exist_ok=True)
    cmd = [os.environ.get("CC", "gcc"), "-O2", "-std=c11", "-shared", "-I", str(ROOT),
           "-o", str(_LIB), *map(str, _SOURCES)]
    cmd += ["-static-libgcc"] if os.name == "nt" else ["-fPIC"]
    subprocess.run(cmd, check=True)
    return _LIB


def _i32(a):
    return np.ascontiguousarray(a, dtype=np.int32)


class Rules:
    """Batched access to the C rules. Every call works on boards[idx] in place."""

    def __init__(self):
        lib = ctypes.CDLL(str(_build_lib()))
        i8 = np.ctypeslib.ndpointer(np.int8, flags="C_CONTIGUOUS")
        i32 = np.ctypeslib.ndpointer(np.int32, flags="C_CONTIGUOUS")
        lib.env_board_size.restype = ctypes.c_int
        lib.env_init.argtypes = [i8, ctypes.c_int]
        lib.env_init.restype = None
        lib.env_flips.argtypes = [i8, i32, i32, ctypes.c_int, i8]
        lib.env_flips.restype = None
        lib.env_apply.argtypes = [i8, i32, i32, i32, ctypes.c_int, i32]
        lib.env_apply.restype = ctypes.c_int
        if lib.env_board_size() != 64:
            raise RuntimeError("board_t is not 64 bytes; numpy layout would not match")
        self._lib = lib
        start = np.zeros((1, 64), np.int8)
        lib.env_init(start, 1)
        self.init_board = start[0].copy()

    def flips(self, boards, idx, color):
        """(len(idx), 64) int8: discs flipped by each move, 0 where illegal."""
        out = np.zeros((len(idx), 64), np.int8)
        if len(idx):
            self._lib.env_flips(boards, _i32(idx), _i32(color), len(idx), out)
        return out

    def apply(self, boards, idx, color, act):
        """Play the moves in place. Returns the color to move next per game (-1 = game over)."""
        nxt = np.empty(len(idx), np.int32)
        if len(idx):
            bad = self._lib.env_apply(boards, _i32(idx), _i32(color), _i32(act), len(idx), nxt)
            if bad:
                raise RuntimeError(f"{bad} illegal move(s) reached the rules")
        return nxt


def encode(boards, color, flips):
    """Network input from the view of `color` (the side to move).

    Planes: my stones, opponent's stones, legal moves, all ones.
    Returns obs float32 (k, 4, 8, 8) and the legal-move mask bool (k, 64).
    """
    k = len(color)
    c = np.asarray(color, dtype=np.int8)[:, None]
    mask = flips > 0
    obs = np.empty((k, 4, 64), np.float32)
    obs[:, 0] = boards == c
    obs[:, 1] = boards == 1 - c
    obs[:, 2] = mask
    obs[:, 3] = 1.0
    return obs.reshape(k, 4, 8, 8), mask


def result_for(boards, color):
    """+1 / 0 / -1 per game for `color`, by disc count."""
    c = np.asarray(color, dtype=np.int8)[:, None]
    mine = (boards == c).sum(1)
    theirs = (boards == 1 - c).sum(1)
    return np.sign(mine - theirs).astype(np.float32)


# ---------------------------------------------------------------- agents
# act(obs, mask, rng) -> int32 array of squares, one per position

class NetAgent:
    def __init__(self, net, device, greedy):
        self.net, self.device, self.greedy = net, device, greedy

    @torch.no_grad()
    def act(self, obs, mask, rng):
        o = torch.as_tensor(obs, device=self.device)
        m = torch.as_tensor(mask, device=self.device)
        logits, _ = self.net(o, m)
        a = logits.argmax(1) if self.greedy else Categorical(logits=logits).sample()
        return a.cpu().numpy().astype(np.int32)


class RandomAgent:
    def act(self, obs, mask, rng):
        score = rng.random(mask.shape)
        score[~mask] = -1.0
        return score.argmax(1).astype(np.int32)


class PositionalAgent:
    """Plays the legal square with the best classic square weight (corners good,
    squares next to corners bad). Ties are broken at random."""

    WEIGHTS = np.array([
        100, -20, 10,  5,  5, 10, -20, 100,
        -20, -50, -2, -2, -2, -2, -50, -20,
         10,  -2, -1, -1, -1, -1,  -2,  10,
          5,  -2, -1, -1, -1, -1,  -2,   5,
          5,  -2, -1, -1, -1, -1,  -2,   5,
         10,  -2, -1, -1, -1, -1,  -2,  10,
        -20, -50, -2, -2, -2, -2, -50, -20,
        100, -20, 10,  5,  5, 10, -20, 100,
    ], dtype=np.float64)

    def act(self, obs, mask, rng):
        score = self.WEIGHTS[None, :] + rng.random(mask.shape) * 0.5
        score[~mask] = -np.inf
        return score.argmax(1).astype(np.int32)


# ---------------------------------------------------------------- games

def play_match(rules, a, b, n, rng):
    """n games of agent a vs agent b; a is black in the first half, white in the second.
    Returns (wins, draws, losses) for a."""
    boards = np.tile(rules.init_board, (n, 1))
    turn = np.full(n, BLACK, np.int32)
    a_color = np.where(np.arange(n) < n // 2, BLACK, WHITE).astype(np.int32)
    while (turn >= 0).any():
        for agent, is_a in ((a, True), (b, False)):
            idx = np.flatnonzero((turn >= 0) & ((turn == a_color) == is_a))
            if len(idx) == 0:
                continue
            color = turn[idx]
            obs, mask = encode(boards[idx], color, rules.flips(boards, idx, color))
            turn[idx] = rules.apply(boards, idx, color, agent.act(obs, mask, rng))
    r = result_for(boards, a_color)
    return int((r > 0).sum()), int((r == 0).sum()), int((r < 0).sum())


def random_positions(rules, n, rng):
    """n positions from random games, each stopped at a random move number.
    Returns boards (n, 64) int8 and the color to move (n,) int32."""
    boards = np.empty((n, 64), np.int8)
    colors = np.empty(n, np.int32)
    one = np.zeros(1, np.int32)
    k = 0
    while k < n:
        b = rules.init_board[None].copy()
        turn = BLACK
        for _ in range(rng.integers(0, 58)):
            moves = np.flatnonzero(rules.flips(b, one, [turn])[0] > 0)
            turn = int(rules.apply(b, one, [turn], [rng.choice(moves)])[0])
            if turn < 0:
                break
        if turn >= 0:
            boards[k], colors[k] = b[0], turn
            k += 1
    return boards, colors


class SelfPlayEnv:
    """n games in parallel. In each game the learner plays one color (random per game)
    and the opponent agent of the game's group plays the other.

    Observations are always at the learner's turn. step() plays the learner's moves,
    then opponent moves until every game is back at the learner's turn. A finished
    game gives the learner +1 / 0 / -1 on the move that ended it and restarts.
    Set `opponents[g]` for every group before reset().
    """

    def __init__(self, rules, n, n_groups, rng):
        self.rules, self.n, self.rng = rules, n, rng
        self.boards = np.empty((n, 64), np.int8)
        self.turn = np.empty(n, np.int32)
        self.learner = np.empty(n, np.int32)
        self.group = np.arange(n) % n_groups
        self.opponents = [None] * n_groups
        self._all = np.arange(n)

    def reset(self):
        self._new_games(self._all)
        self._play_opponents()
        return self._observe()

    def step(self, actions):
        self.turn[:] = self.rules.apply(self.boards, self._all, self.learner, actions)
        self._play_opponents()
        done = self.turn < 0
        reward = np.zeros(self.n, np.float32)
        if done.any():
            idx = np.flatnonzero(done)
            reward[idx] = result_for(self.boards[idx], self.learner[idx])
            self._new_games(idx)
            self._play_opponents()
        obs, mask = self._observe()
        return obs, mask, reward, done

    def _new_games(self, idx):
        self.boards[idx] = self.rules.init_board
        self.turn[idx] = BLACK
        self.learner[idx] = self.rng.integers(0, 2, len(idx))

    def _play_opponents(self):
        while True:
            waiting = (self.turn >= 0) & (self.turn != self.learner)
            if not waiting.any():
                return
            for g, agent in enumerate(self.opponents):
                idx = np.flatnonzero(waiting & (self.group == g))
                if len(idx) == 0:
                    continue
                color = self.turn[idx]
                obs, mask = encode(self.boards[idx], color,
                                   self.rules.flips(self.boards, idx, color))
                self.turn[idx] = self.rules.apply(self.boards, idx, color,
                                                  agent.act(obs, mask, self.rng))

    def _observe(self):
        flips = self.rules.flips(self.boards, self._all, self.learner)
        return encode(self.boards, self.learner, flips)
